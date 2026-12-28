/*=============================================================================

 File   : DX12Backend.h
 Desc   : GraphicsSystem と DX12 の機能クラスを接続する。

------------------------------------------------------------------------------

 Date   : 2026/09/30
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _DX12_BACKEND_H_
#define _DX12_BACKEND_H_

#include "Utility/Include/WindowsHeaders.h"
#include "Graphics/DX12Device.h"
#include "Graphics/DX12Descriptors.h"
#include "Graphics/DX12Presentation.h"
#include "Graphics/DX12Resources.h"
#include "Graphics/DX12Pipelines.h"
#include "Graphics/DX12Frames.h"
#include "Graphics/IRenderPass.h"
#include "Graphics/RenderGraph.h"
#include "Graphics/RenderPipeline.h"
#include "Graphics/RenderWorld.h"
#include "Graphics/Camera.h"
#include "Graphics/OverlayHook.h"
#include "Graphics/RenderTarget.h"
#include <memory>
#include <span>
#include <vector>

namespace Hestia
{
    /// @brief GraphicsSystem からの要求を受け、各機能クラスの初期化順と連携を管理する。
    class DX12Backend
    {
        SIZE m_clientSize{};                            // BackBuffer の寸法。最小化中は {0, 0}
        const RenderTarget* m_gameTarget = nullptr;     // メインスレッド所有のゲーム描画先。識別キーとして借用する
        const RenderTarget* m_presentTarget = nullptr;  // BackBuffer へコピーする描画先。null はコピーなし
        const Material* m_missingMaterial = nullptr;    // 未指定 Slot の代替。AssetSystem から借用
        DX12Device m_device;
        DX12Descriptors m_descriptors;
        DX12Presentation m_presentation;
        DX12Resources m_resources;
        DX12Pipelines m_pipelines;
        DX12Frames m_frames;
        std::vector<std::unique_ptr<IOverlayHook>> m_overlayHooks; // 登録順に RecordMain・PostExecute を呼ぶ
        RenderWorld m_world;
        std::vector<RenderView> m_views;                // BeginFrameInternal で確定し、EndFrameInternal まで保持する
        bool m_staticInstancesStale = false;            // Material の Shader が差し替わり、Static の再パックが要る

        RenderPipeline m_pipeline;
        std::vector<ShadingModel> m_shadingModels;
        std::uint64_t m_viewFrame = 0;                  // ビューを描いたフレームの番号。前フレームの画像が続いているかを見る

        // 1 つのジョブで続けて記録する Pass。連続する CS はリストを分けないよう 1 つにまとめる
        struct PassJob
        {
            std::uint32_t viewIndex;
            std::span<const GraphPass> passes;          // m_graphs の中の範囲。今フレームだけ有効
        };
        std::vector<RenderGraph> m_graphs;              // ビューの添字で引く。毎フレーム組み立て直す
        std::vector<PassJob> m_passJobs;                // ビューの順、Pass の順。そのまま提出順になる
        std::vector<PassOutput> m_passOutputs;          // m_passJobs と同じ添字。容量をフレームをまたいで残す
        std::vector<ID3D12CommandList*> m_submitLists;  // 今フレームで送るリスト。計測の開始、全ジョブ、画面への出力の順に並べる

    public:
        DX12Backend() = default;
        ~DX12Backend()
        {
            Finalize();
        };

        /// @brief ゲーム描画先を設定し、BackBuffer へのコピー元も同じ描画先にする
        void SetGameTarget(const RenderTarget* target)
        {
            m_gameTarget = target;
            m_presentTarget = target;
        }
        void SetPresentTarget(const RenderTarget* target) { m_presentTarget = target; }
        void SetMissingMaterial(const Material* material) { m_missingMaterial = material; }
        /// @brief Material を同期し、Shader が差し替わったら次の Frame Setup で Static を詰め直す
        void SyncMaterial(const MaterialSyncData& data);
        /// @brief 資源と Material の同期後に、Clear・削除・追加と更新の順で永続描画列を更新する
        void SyncStatic(const StaticRenderableChanges& changes);
        /// @brief .scrsh の PSO を作り、Pass を登録する
        void RegisterScreenEffect(const ScreenEffect& effect);
        /// @brief .litsh の PSO を作り、値を置き換える
        void SyncShadingModel(const LightingShader& shader, PackedProperties properties);
        void AddOverlayHook(std::unique_ptr<IOverlayHook> hook);
        void ClearOverlayHooks();

        /// @pre SetGameTarget でゲーム描画先を設定済み
        /// @note D3D12／DXGI の失敗やクライアント領域が空の場合は Fatal で終了する
        void Initialize(HWND hWnd, int width, int height, Vector2 initialGameSize = {}, bool debugLayer = true);
#if HESTIA_TEST
        /// @brief 初期化前に、GPU 計測のスモークテストで使うアダプタを WARP に固定するかを指定する
        void ForceWarpAdapterForTest(bool forceWarp)
        {
            m_forceWarp = forceWarp;
        }
#endif
        void Finalize();
        void Update();
        void ResizeBackBuffer(int width, int height);
        void ResizeRenderTarget(const RenderTarget* target, int width, int height);
        void WaitForGPU() { m_device.WaitForGPU(); }

        /// @brief カメラ提出一覧を受け取り、1フレーム分の描画・オーバーレイ・Presentを実行する
        void RenderFrame(RenderFramePacket& packet, std::size_t slotIndex);

        /// @brief CPU Mesh の Stream と Index を Default Heap Buffer へ登録
        void UploadMesh(AssetHandle<Mesh> handle, const Mesh& mesh);

        /// @brief RGBA8 Texture を作成して画素を同じ Direct Queue へ送信
        void UploadTexture(
            AssetHandle<Texture> handle,
            const TextureDesc& desc,
            const void* pixels,
            size_t rowPitch,
            size_t slicePitch);

        ID3D12Device* GetDevice()
        {
            return m_device.GetDevice();
        }

        ID3D12CommandQueue* GetCommandQueue()
        {
            return m_device.GetQueue();
        }

    private:
        // CPU Asset の参照を GPU 資源へ解決して Static を登録・更新する。Mesh を解決できなければ登録を外す
        void UpsertStatic(const StaticRenderableData& data);

#if HESTIA_PROFILER_ENABLED
        // OS と DXGI の問い合わせを間引きつつ、所有資源の統計を Profiler へ提出する
        void CollectMemoryStats();

        MemoryStats m_memorySample;                     // 直近に問い合わせた OS・VRAM の値
        ProfileClock::time_point m_nextMemorySample{};  // 次に OS へ問い合わせる時刻
#endif
#if HESTIA_TEST
        bool m_forceWarp = false;
#endif
        // 最小化中は、メイン SwapChain へ出力しない
        bool IsMinimized() const { return m_clientSize.cx == 0; }
        // ビューと定数を確定し、提出の解決まで済ませる
        bool BeginFrameInternal(const RenderFramePacket& packet);
        // 画面への出力を記録し、全リストの送信、Present、フレーム完了の Signal の順に積む
        void EndFrameInternal(std::size_t slotIndex);
        // 描画先のコピーとオーバーレイを BackBuffer へ記録する。Present するものがなければ false を返す
        bool RecordOutput(DX12CommandRecorder& recorder, std::size_t slotIndex);
        // SubMesh 順に Material を解決し、未指定の Slot には代替 Material を割り当てる
        void ResolveMaterials(const DXMesh& mesh, std::span<const Material* const> slots,
            std::vector<const DXMaterial*>& materials) const;
        // パスが読むだけで済むよう、Static の再パック、PSO の作成、定数の転送を済ませる
        void PrepareResources();
        // 1 つのビューの Pass を並べ、使うテクスチャとバリア、シェーダーへ渡す値を決める。画像の状態の追跡を進めるのはここだけ
        void SetupView(RenderView& view, RenderGraph& graph, const DirectionalLightData& light, const RenderSettings& settings);
        // 全 Pass の準備をし、記録するジョブを並べる
        void PreparePasses(const PassExecuteContext& context);
        // ジョブの Pass を順に、バリア・クリア・Execute の順で記録する
        void RunPassJob(const PassExecuteContext& context, std::size_t jobIndex);
        // Pass のジョブをワーカーへ発行し、先頭の 1 件を自分で処理して残りの完了を待つ
        void ExecutePasses(const PassExecuteContext& context);
        // ジョブの順にリストを並べ、統計と時間を提出する
        void SubmitPasses();
#if HESTIA_PROFILE_COUNTERS
        std::string m_lightName;
#endif
    };
}

#endif // _DX12_BACKEND_H_
