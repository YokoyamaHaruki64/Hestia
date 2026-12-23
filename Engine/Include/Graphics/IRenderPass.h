/*=============================================================================

 File   : IRenderPass.h
 Desc   : 描画Passの実行の契約と、パスが共有する描画データを定義する

------------------------------------------------------------------------------

 Date   : 2026/11/09
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _I_RENDER_PASS_H_
#define _I_RENDER_PASS_H_

#include "Graphics/DX12Types.h"
#include "Graphics/Camera.h"

#include "Profiler/ProfilerConfig.h"
#include "Profiler/ProfilerTypes.h"

#include <array>
#include <bit>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Hestia
{
    class DX12CommandRecorder;
    class DX12Frames;
    class DX12Resources;
    class DX12Descriptors;
    class DX12Pipelines;
    class RenderTarget;
    class RenderWorld;
    struct DXMaterial;
    struct DXRenderTarget;
    struct MaterialShaderPass;

    /// @brief 描画Pass間で共有する描画先ターゲット
    struct PassTargets
    {
        DXRenderTarget* color = nullptr;
        DXRenderTarget* shadowMap = nullptr;            // 影を描かないビューでは null
    };

    /// @brief 描画の並びを決める 128 ビットのキー。上位から比べる
    /// @note 不透明と影は high に RenderQueue16・Shader24・Pass8・空き16、透明は RenderQueue16・奥行き32・Pass8・空き8。
    /// low は共通で Mesh24・SubMesh16・Material24。番号をそのまま入れるので、不透明のキーが同じなら描画の内容も同じ
    struct SortKey
    {
        static constexpr unsigned int INDEX_BITS = 24;      // Shader・Mesh・Material の Handle の index
        static constexpr unsigned int PASS_BITS = 8;        // Shader の中の Pass の番号
        static constexpr unsigned int SUB_MESH_BITS = 16;

        std::uint64_t high = 0;
        std::uint64_t low = 0;
        bool operator==(const SortKey&) const = default;

        /// @brief 不透明と影の上位。同じ描画状態を隣に並べる
        static std::uint64_t MakeOpaqueHigh(std::uint16_t queue, std::uint32_t shader, std::size_t pass)
        {
            return (static_cast<std::uint64_t>(queue) << 48) | (static_cast<std::uint64_t>(shader) << 24) | (pass << 16);
        }

        /// @brief 透明の上位。奥から手前へ並べる
        static std::uint64_t MakeTransparentHigh(std::uint16_t queue, float viewDepth, std::size_t pass)
        {
            // 符号付きの float を大小の順が保たれる整数へ変え、奥ほど小さくなるよう反転する
            const auto bits = std::bit_cast<std::uint32_t>(viewDepth);
            const auto ordered = (bits & 0x80000000u) ? ~bits : (bits | 0x80000000u);
            return (static_cast<std::uint64_t>(queue) << 48) | (static_cast<std::uint64_t>(~ordered) << 16) | (pass << 8);
        }

        /// @brief 共通の下位
        static std::uint64_t MakeLow(std::uint32_t mesh, std::size_t subMesh, std::uint32_t material)
        {
            return (static_cast<std::uint64_t>(mesh) << 40) | (static_cast<std::uint64_t>(subMesh) << 24) | material;
        }
    };

    /// @brief 描画パスへ振り分けた RenderItem と Shader Pass の組
    struct DrawCommand
    {
        SortKey sortKey;
        const MaterialShaderPass* shaderPass; // AssetSystem が所有する Pass を記録完了まで借用
        std::size_t renderItemIndex;
    };

    /// @brief 1 Drawで記録するソート済みコマンド列の範囲
    struct DrawBatch
    {
        std::size_t first;
        std::size_t count;
    };

    /// @brief 収集した可視物。パスのビューごとの作業データとして持ち、容量をフレームをまたいで残す
    struct VisibleSet
    {
        std::vector<uint32_t> indices;                  // カリングの作業配列
        std::vector<RenderItem> items;                  // コマンドの renderItemIndex が指す解決済み SubMesh
        std::vector<DrawCommand> commands;              // 不透明と影。同じ描画状態をまとめる順に並べ替える
        std::vector<DrawCommand> transparentCommands;   // 透明。奥から手前へ並べ替える

        /// @brief 容量を残して空にする
        void Clear()
        {
            items.clear();
            commands.clear();
            transparentCommands.clear();
        }
    };

    /// @brief Frame Setup で確定する 1 ビュー分の描画設定。パスの実行中は読むだけ
    struct RenderView
    {
        const RenderTarget* target = nullptr;           // 描画先の識別キー。メインスレッド所有のため値は読まない
        PassTargets targets;                            // color は確保できたビューだけを積むため非 null
        CameraConstants camera;
        CameraClearMode clearMode;
        const DXMaterial* backgroundMaterial = nullptr; // clearMode が Material のビューで全画面に描く。未同期なら null
        bool renderUI = false;
        bool drawsShadow = false;                       // ShadowMap があり、カスケード数分の DSV がそろっている
#if HESTIA_PROFILE_COUNTERS
        std::string name;
#endif
        D3D12_GPU_VIRTUAL_ADDRESS cameraAddress = 0;                        // 今フレームの Upload 領域に書いたカメラ定数
        D3D12_GPU_VIRTUAL_ADDRESS lightAddress = 0;                         // Forward 用のライト定数
        std::array<D3D12_GPU_VIRTUAL_ADDRESS, 4> shadowLightAddresses{};    // cascadeIndex だけ変えたカスケードごとのライト定数
        std::array<Matrix4x4_SIMD, 4> shadowViewProjections{};             // カリングと Shader で共用する光源側の行列
        std::uint16_t gpuShadowScope = NO_PARENT_SCOPE; // Shadow の GPU 区間。カスケードの区間の親。計測しない場合は NO_PARENT_SCOPE
    };

    /// @brief パスの実行が読む、Frame Setup で確定したフレームの資源と計画
    /// @note PSO と Material 定数は Frame Setup で解決済み。frames はスレッドセーフな操作（BeginRecord など）にだけ使う
    struct PassExecuteContext
    {
        DX12Frames& frames;
        const DX12Resources& resources;
        const DX12Descriptors& descriptors;
        const DX12Pipelines& pipelines;
        const RenderWorld& world;
        std::span<const RenderView> views;
        std::string_view lightName;                     // 影の統計の項目名。件数を数えない構成では空
        bool countStats = false;                        // 描画件数とカリング件数を数えて出力に書く
    };

    /// @brief パスが件数を足す描画統計の項目。Submit でレンダースレッドが Profiler へ提出し直す
    struct PassStatsEntry
    {
        std::string_view name;                          // Submit まで生存する文字列
        RenderStatsKind kind = RenderStatsKind::Pass;
        std::uint32_t depth = 0;                        // パスの出力の中での入れ子の深さ。直前の浅い項目が親
        RenderCounters render;
        CullingCounters culling;
    };

    /// @brief パスの 1 ビュー分の出力。そのジョブだけが書き、Submit でレンダースレッドが読む
    struct PassOutput
    {
        std::vector<ID3D12CommandList*> commandLists;   // Close 済み。提出する順に並べる
        std::vector<PassStatsEntry> stats;              // 深さ優先の順。countStats のときだけ書く
        RenderPassTimes times{};                        // 段階ごとの CPU 時間。分割したジョブの分も合計する

        /// @brief 容量を残して空にする
        void Clear()
        {
            commandLists.clear();
            stats.clear();
            times.fill(0.0f);
        }
    };

    /// @brief 種類ごとに 1 つ持つ描画パス。ビューは引数で受け取る
    class IRenderPass
    {
    public:
        virtual ~IRenderPass() = default;

        /// @brief 1 ビュー分を準備して記録する。ジョブの中で呼ばれる
        /// @param viewIndex context.views の添字。パスはビューごとの作業データをこの添字で選ぶ
        /// @note 読むのは context だけで、書くのは自分のビューごとの作業データと output だけ。
        /// 状態遷移とクリアはパス間でレンダースレッドが行うため、パスは描画先の設定と描画だけを記録する。
        /// 中で分割したジョブは HelpWait で待ち、戻る時点で全作業を終える
        virtual void Execute(const PassExecuteContext& context, std::uint32_t viewIndex, PassOutput& output) = 0;
    };

    /// @brief 確定済みバッチごとに PSO・Material・インスタンスを設定して描画を記録する
    /// @return 記録した描画件数。context.countStats が false なら空
    /// @note PSO・Material・インスタンスのいずれかを設定できないバッチは記録しない
    RenderCounters RecordDrawBatches(DX12CommandRecorder& recorder, std::span<const RenderItem> items,
        std::span<const DrawCommand> commands, std::span<const DrawBatch> batches, const PassExecuteContext& context);
}

#endif // _I_RENDER_PASS_H_
