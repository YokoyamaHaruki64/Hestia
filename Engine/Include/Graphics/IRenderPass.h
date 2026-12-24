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
#include "Graphics/DX12Frames.h"
#include "Graphics/Camera.h"
#include "Graphics/RenderSubmission.h"
#include "Graphics/ViewTextures.h"

#include "Profiler/ProfilerConfig.h"
#include "Profiler/ProfilerTypes.h"

#include <array>
#include <bit>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Hestia
{
    class DX12Resources;
    class DX12Descriptors;
    class DX12Pipelines;
    class IRenderPass;
    class LightingShader;
    class RenderTarget;
    class RenderWorld;
    struct DXMaterial;
    struct MaterialShaderPass;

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
        ViewTextures* textures = nullptr;               // 描画先を確保できたビューだけを積むため非 null。パスは読むだけ
        CameraConstants camera;
        CameraClearMode clearMode;
        const DXMaterial* backgroundMaterial = nullptr; // clearMode が Material のビューで全画面に描く。未同期なら null
        bool renderUI = false;
        bool drawsShadow = false;                       // 影の範囲を計算でき、ShadowMap へ描く
#if HESTIA_PROFILE_COUNTERS
        std::string name;
#endif
        D3D12_GPU_VIRTUAL_ADDRESS cameraAddress = 0;                        // 今フレームの Upload 領域に書いたカメラ定数
        D3D12_GPU_VIRTUAL_ADDRESS lightAddress = 0;                         // Forward 用のライト定数
        std::array<D3D12_GPU_VIRTUAL_ADDRESS, 4> shadowLightAddresses{};    // cascadeIndex だけ変えたカスケードごとのライト定数
        std::array<Matrix4x4_SIMD, 4> shadowViewProjections{};             // カリングと Shader で共用する光源側の行列
    };

    /// @brief .litsh の CS と値。並びの添字が ShadingModel の番号で、0 は使わない
    struct ShadingModel
    {
        const LightingShader* shader = nullptr;         // AssetSystem から借用。未登録の番号は null
        PackedProperties properties;
        D3D12_GPU_VIRTUAL_ADDRESS address = 0;          // 今フレームに転送した properties。値がなければ 0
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
        std::span<const ShadingModel> shadingModels;
        std::span<const UIDrawItem> uiItems;
        const Material* missingMaterial = nullptr;      // 未指定の Slot の代替。AssetSystem から借用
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
        std::optional<DX12CommandRecorder> recorder;    // 記録中のリスト。バリアと CS のパスはここへ続けて記録する
        std::vector<PassStatsEntry> stats;              // 深さ優先の順。countStats のときだけ書く
        RenderPassTimes times{};                        // 段階ごとの CPU 時間。分割したジョブの分も合計する

        /// @brief 記録中のリストを返す。なければ借りて始める
        DX12CommandRecorder& GetRecorder(DX12Frames& frames)
        {
            if (!recorder)
                recorder.emplace(frames.BeginRecord());
            return *recorder;
        }

        /// @brief 記録中のリストを閉じて提出順に並べる。自分でリストを借りるパスは、足す前に呼んで順番を保つ
        void CloseRecorder()
        {
            if (!recorder)
                return;
            commandLists.push_back(recorder->Close());
            recorder.reset();
        }

        /// @brief 容量を残して空にする
        void Clear()
        {
            commandLists.clear();
            recorder.reset();
            stats.clear();
            times.fill(0.0f);
        }
    };

    /// @brief Pass がテクスチャを使う方法。バリアと書き込み先をここから決める
    enum class TextureAccess
    {
        Read,           // SRV。ピクセルシェーダーと CS の両方から読める状態
        RenderTarget,
        DepthWrite,
        Write,          // CS からの UAV への書き込み。画面全体を書き直す
    };

    struct TextureUse
    {
        TextureId texture;
        TextureAccess access;
        bool clear = false;     // Pass の前にクリアする。RenderTarget と DepthWrite だけ
    };

    /// @brief ビューによって使わない機能
    enum class RenderFeature { Always, Shadow, UI };

    /// @brief Pass の宣言。作った後は変わらない
    struct RenderPassDesc
    {
        std::string_view name;                          // Fatal の本文と GPU 区間に出す。Pass より長く生存する文字列
        std::vector<TextureUse> uses;                   // 読むもの、書くものの順
        GpuBreakdownCategory category = GpuBreakdownCategory::Count; // Count は、Pass の中で区間を分けて測るもの
        RenderFeature feature = RenderFeature::Always;
    };

    /// @brief TextureUse の名前を、RenderGraph が実際の画像に置き換えたもの
    struct PassTexture
    {
        TextureId id;
        TextureAccess access;
        bool clear;
        const ViewImage* image;                         // ViewTextures が所有。今フレームだけ有効
    };

    /// @brief RenderGraph が決めた、1 つの Pass の 1 ビュー分の実行内容
    struct GraphPass
    {
        IRenderPass* pass = nullptr;                    // 非所有
        bool enabled = true;                            // false のものは Build が取り除く
        const PackedProperties* properties = nullptr;   // .scrsh の値。フレームの設定から借用し、null は使わない
        std::vector<PassTexture> textures;              // 宣言の uses と同じ並び。書かれていないものを読む分は除く
        std::array<std::uint32_t, MAX_VIEW_TEXTURES> textureIndices{};  // シェーダーが名前の番号で引く SRV。読む名前以外は黒
        D3D12_GPU_VIRTUAL_ADDRESS textureTable = 0;     // 今フレームに転送した textureIndices
        std::vector<D3D12_RESOURCE_BARRIER> barriers;
        std::uint16_t gpuScope = NO_PARENT_SCOPE;       // バリアを含む Pass 全体の GPU 区間
    };

    /// @brief 種類ごとに 1 つ持つ描画パス。ビューは引数で受け取る
    class IRenderPass
    {
    public:
        explicit IRenderPass(RenderPassDesc desc) : m_desc(std::move(desc)) {}
        virtual ~IRenderPass() = default;

        const RenderPassDesc& GetDesc() const { return m_desc; }

        /// @brief 全ビューで共通の準備と、ビューごとの作業データの用意をする。Frame Setup で 1 回呼ばれる
        virtual void Prepare(const PassExecuteContext& context) { (void)context; }

        /// @brief 1 ビュー分を準備して記録する。ジョブの中で呼ばれる
        /// @param viewIndex context.views の添字。パスはビューごとの作業データをこの添字で選ぶ
        /// @param node 使う画像と値
        /// @note 読むのは context だけで、書くのは自分のビューごとの作業データと output だけ。
        /// 状態遷移とクリアは RenderGraph が先に記録するため、パスは描画先の設定と描画だけを記録する。
        /// 中で分割したジョブは HelpWait で待ち、戻る時点で全作業を終える
        virtual void Execute(const PassExecuteContext& context, std::uint32_t viewIndex, const GraphPass& node,
            PassOutput& output) = 0;

    private:
        RenderPassDesc m_desc;
    };

    /// @brief 確定済みバッチごとに PSO・Material・インスタンスを設定して描画を記録する
    /// @return 記録した描画件数。context.countStats が false なら空
    /// @note PSO・Material・インスタンスのいずれかを設定できないバッチは記録しない
    RenderCounters RecordDrawBatches(DX12CommandRecorder& recorder, std::span<const RenderItem> items,
        std::span<const DrawCommand> commands, std::span<const DrawBatch> batches, const PassExecuteContext& context);
}

#endif // _I_RENDER_PASS_H_
