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
#include "Graphics/ForwardRenderPass.h"
#include "Graphics/RenderWorld.h"
#include "Graphics/ShadowPass.h"
#include "Graphics/UIRenderPass.h"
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
        bool m_isInitialized = false;                  // Initialize から Finalize まで true。未初期化の Graphics での Upload・描画を断る
        SIZE m_clientSize{};                            // BackBuffer の寸法。最小化中は {0, 0}
        bool m_presentMain = false;                     // 今フレームでメイン SwapChain へ出力するか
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
        ShadowPass m_shadowPass;
        ForwardRenderPass m_forwardPass;
        UIRenderPass m_uiPass;
        RenderWorld m_world;
        std::vector<const DXMaterial*> m_resolvedMaterials; // 同じ Mesh と Slot 列が続く間だけ再利用する解決結果
        std::vector<RenderView> m_views;                // BeginFrameInternal で確定し、EndFrameInternal まで保持する
        bool m_staticInstancesStale = false;            // Material の Shader が差し替わり、Static の再パックが要る

        // パス×ビューの 1 件。出力はビューとパスで決まる位置に置き、ジョブの終わった順に依らない
        struct PassJob
        {
            IRenderPass* pass;
            std::uint32_t viewIndex;
            PassOutput* output;
        };
        enum class PassSlot : std::size_t { Shadow, Forward, UI, Count };  // ビューごとの出力の並び
        std::vector<PassOutput> m_passOutputs;          // ビュー × PassSlot::Count。容量をフレームをまたいで残す
        std::vector<PassJob> m_passJobs;                // 今フレームに実行するパス。先頭をレンダースレッドが自分で処理する
        std::vector<ID3D12CommandList*> m_submitLists;  // パス間とパスのリストを提出順に並べたもの

    public:
        static constexpr size_t MAX_DRAW_COUNT = 1000000;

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
        bool ResizeBackBuffer(int width, int height);
        bool ResizeScreen(int width, int height);
        bool ResizeRenderTarget(const RenderTarget* target, int width, int height);
        void WaitForGPU() { m_device.WaitForGPU(); }

        /// @brief カメラ提出一覧を受け取り、1フレーム分の描画・オーバーレイ・Presentを実行する
        void RenderFrame(RenderFramePacket& packet, std::size_t slotIndex);

        /// @brief CPU Mesh の Stream と Index を Default Heap Buffer へ登録
        bool UploadMesh(AssetHandle<Mesh> handle, const Mesh& mesh);

        /// @brief RGBA8 Texture を作成して画素を同じ Direct Queue へ送信
        bool UploadTexture(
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
        // ビューと定数を確定し、提出の解決まで済ませる
        bool BeginFrameInternal(const RenderFramePacket& packet);
        // 作業列を空にし、オーバーレイ・送信・Present までを行う
        void EndFrameInternal(std::size_t slotIndex);
        // SubMesh 順に Material を解決し、未指定の Slot には代替 Material を割り当てる
        void ResolveMaterials(const DXMesh& mesh, std::span<const Material* const> slots,
            std::vector<const DXMaterial*>& materials) const;
        // Dynamic の提出を GPU 資源へ解決して RenderWorld へ積む
        void ResolveSubmissions(const RenderFramePacket& packet);
        // パスが読むだけで済むよう、Static の再パック、PSO の作成、Material 定数の転送、作業データの用意を済ませる
        void PrepareFrame();
        // パス×ビューをワーカーへ発行し、先頭の 1 件を自分で処理して残りの完了を待つ
        void ExecutePasses(const PassExecuteContext& context);
        // ビューごとにパス間のリスト（遷移とクリア）を挟んでパスのリストを並べ、統計と時間を提出する
        void SubmitPasses();
        PassOutput& GetPassOutput(std::uint32_t viewIndex, PassSlot slot)
        {
            return m_passOutputs[viewIndex * static_cast<std::size_t>(PassSlot::Count) + static_cast<std::size_t>(slot)];
        }
#if HESTIA_PROFILE_COUNTERS
        std::string m_lightName;
#endif
    };
}

#endif // _DX12_BACKEND_H_
