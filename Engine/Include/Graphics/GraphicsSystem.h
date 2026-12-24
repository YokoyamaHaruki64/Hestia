/*=============================================================================

 File   : GraphicsSystem.h
 Desc   : GraphicsSystem クラスの宣言。Engineのグラフィックス関連の処理を管理する。

------------------------------------------------------------------------------

 Date   : 2026/10/08
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _GRAPHICS_SYSTEM_H_
#define _GRAPHICS_SYSTEM_H_

#include "Graphics/RenderSubmission.h"
#include "Graphics/Camera.h"
#include "Graphics/OverlayHook.h"
#include "Graphics/RenderTarget.h"
#include <array>
#include <condition_variable>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <thread>
#include <string_view>
#include <vector>
#include "Utility/Include/WindowsHeaders.h"
#include "Utility/Include/Math/Vector2.h"

struct ID3D12Device;
struct ID3D12CommandQueue;

namespace Hestia
{
    class DX12Backend;
    class IRenderCommand;
    class LightingShader;

    class GraphicsSystem
    {
    public:

        /// @brief 今フレームの描画対象の配列を、返却された行を空にして借用する。ほかの行は前の値が残る
        /// @param rendererCount renderId を持ち得る物体の数。全員が新しく取得しても足りるまで先に伸ばす
        /// @return 書き込み先。未初期化の場合は null
        /// @note Main で呼ぶ。異なる行へは別々のスレッドから書いてよい。次の Render までに書き終える
        static RenderObjects* BeginRenderObjects(std::size_t rendererCount);
        /// @brief 描画対象の行の番号を取る。複数のジョブから同時に呼べる
        /// @pre BeginRenderObjects の後
        static std::uint32_t AcquireRenderId();
        /// @brief 描画対象の行の番号を返す。Main で呼ぶ。未初期化なら何もしない
        static void ReleaseRenderId(std::uint32_t id);

        /// @brief UI を 3D と独立した提出列にコピーする
        /// @return 無効な Mesh の場合は false
        static bool SubmitUI(const UIDrawItem& item);

        /// @brief 1 フレーム分の Static の変化を、次のフレーム先頭の 1 つのコマンドで反映させる
        static void SyncStaticRenderables(StaticRenderableChanges changes);

        /// @brief カメラの描画先と設定を今フレームの描画キューへ提出する
        static void SubmitCamera(const CameraSubmission& submission);

        /// @brief ゲーム描画のカメラ定数と次の Render の背景モード・背景 Material をまとめて設定する
        /// @note カメラ定数は次の設定まで保持し、背景モードと背景 Material は Render ごとに ClearColor と null へ戻す
        static void SetGameCamera(const CameraConstants& camera, CameraClearMode clearMode = CameraClearMode::ClearColor,
            const Material* backgroundMaterial = nullptr, std::string_view name = "DefaultCamera");

        /// @brief 次の Render で使う平行光を提出する。最初の提出を採用する
        static void SubmitDirectionalLight(const DirectionalLightData& light);

        /// @brief 提出済みの設定より priority が大きければ true。設定を組み立てる前に確かめる
        static bool AcceptsRenderSettings(std::int32_t priority);
        /// @brief 次の Render で使う間接光とポストプロセスの設定を提出する。提出しなければ既定値になる
        static void SubmitRenderSettings(RenderSettings settings, std::int32_t priority);
        /// @brief 組み込みの ToneMap。値を Volume が変えるときに、宣言を調べるために使う
        static const ScreenEffect* GetToneMap() { return s_instance ? s_instance->m_toneMap : nullptr; }
        /// @brief 読み込んだ .scrsh を描画できるようにする。未初期化なら何もしない
        static void RegisterScreenEffect(const ScreenEffect& effect);
        /// @brief .litsh の CS と値をレンダー側へ渡す。未初期化なら何もしない
        static void SyncShadingModel(const LightingShader& shader, PackedProperties properties);

        /// @brief 現在適用されているゲームの描画サイズをピクセルで返す
        /// @return 未初期化時は {0, 0}
        static Vector2 GetScreenSize();

        /// @brief 描画記録の開始前に、正の整数ピクセルでゲーム描画先をリサイズする
        /// @return 寸法を受け付けた・変更なし: true / 無効な寸法: false
        /// @note GPU 資源の再作成は次のフレーム先頭でレンダースレッドが行い、その成否は待たない
        static bool ResizeScreen(Vector2 size);

        /// @brief RenderTarget::Resize から描画先のリサイズを通知する
        static bool NotifyRenderTargetResized(const RenderTarget* target, int width, int height);

        const RenderTarget* GetGameRenderTarget() const { return &m_gameTarget; }
        /// @brief ゲームカメラを、ゲーム描画先の現在の寸法に合わせた提出の形で返す
        /// @note ゲーム描画先への自動提出と、自動提出を止めて自分で提出する Editor の両方が使う。有効なカメラは 1 台とし、
        /// 複数ある場合は最後に SetGameCamera したものになる
        CameraSubmission GetGameCameraSubmission() const;

        /// @brief Mesh の頂点 Stream と Index を GPU へ登録
        /// @pre Graphics の初期化から終了までの間に呼ぶ（Asset の登録後処理が使う）
        static bool UploadMesh(AssetHandle<Mesh> handle, const Mesh& mesh);

        /// @brief Texture 画素を GPU へ登録
        /// @pre Graphics の初期化から終了までの間に呼ぶ（Asset の登録後処理が使う）
        static bool UploadTexture(
            AssetHandle<Texture> handle,
            const TextureDesc& desc,
            const void* pixels,
            size_t rowPitch,
            size_t slicePitch,
            std::shared_ptr<const void> pixelOwner = {});

        GraphicsSystem();
        ~GraphicsSystem();
        GraphicsSystem(const GraphicsSystem&) = delete;
        GraphicsSystem& operator=(const GraphicsSystem&) = delete;

        /// @brief Window を使って初期化する
        /// @param hWnd ウィンドウのハンドル
        /// @param width ウィンドウのクライアント幅
        /// @param height ウィンドウのクライアント高さ
        /// @param initialGameSize ゲーム描画先の初期寸法（未指定時はクライアント寸法）
        /// @param debugLayer Development 構成で D3D12 の Debug Layer を有効にするか
        /// @note D3D12／DXGI の失敗やクライアント領域が空の場合は Fatal で終了する
        void Initialize(HWND hWnd, int width, int height, Vector2 initialGameSize = {}, bool debugLayer = true);
        /// @brief 常駐レンダースレッドを起動する。以後の転送・Resize・コマンドはすべてフレーム先頭で消化する
        /// @pre 外部初期化（Editor の ImGui）が Device と Queue の借用を終えている。一度だけ呼ぶ
        void StartRenderThread();
        void StopRenderThread();
        void Finalize();
        void Render();

        /// @brief 必ず 1 回かける ToneMap を読み込む。読めなければ Fatal で終了する
        /// @pre AssetSystem の初期化後
        void LoadToneMap();

        void SetPresentTarget(const RenderTarget* target);
        void SetMissingMaterial(const Material* material);
        void AddOverlayHook(std::unique_ptr<IOverlayHook> hook);
        void ClearOverlayHooks();
        void SetAutoSubmitGameCamera(bool enabled) { m_autoSubmitGameCamera = enabled; }
        void OnWindowResized(int width, int height);
        void Flush(bool waitForGpu = false);

        ID3D12Device* GetInitDevice() const;
        ID3D12CommandQueue* GetInitCommandQueue() const;

        /// @brief 次の描画Packetへ載せる計測IDとModeを設定する
        void SetCurrentFrameProfile(std::uint64_t frameNumber, ProfileRecordMode mode)
        {
            m_currentFrameNumber = frameNumber;
            m_currentProfileMode = mode;
        }
        /// @brief メインスレッドがレンダースレッドへ渡すデータを書く、今フレームの枠の番号
        std::size_t GetWriteSlotIndex() const { return m_writeIndex; }

    private:
        // メインが書き込み、引き渡し後はレンダースレッドだけが読む 1 フレーム分の受け渡し枠
        struct FrameSlot
        {
            std::vector<std::unique_ptr<IRenderCommand>> commands; // フレーム先頭で Order 順に消化する非同期コマンド
            RenderFramePacket packet;
        };

        // 書き込み枠へ積み、次に引き渡すフレームの先頭でレンダースレッドが Order 順に消化する
        void EnqueueCommand(std::unique_ptr<IRenderCommand> command);
        // 引き渡された枠のコマンド消化と描画を、停止要求まで繰り返す
        void RenderThreadMain();

        inline static GraphicsSystem* s_instance = nullptr; // static 提出 API の接続先。Initialize から Finalize まで有効

        std::array<FrameSlot, DX12_FRAME_COUNT> m_slots;
        RenderIdAllocator m_renderIds;                      // 全枠で共通の行の番号
        std::vector<std::uint32_t> m_pendingRenderIds;      // 返却されたが、行をまだ空にしていない番号
        std::vector<std::uint32_t> m_retiredRenderIds;      // 今フレームで空の行を渡す番号。次のフレームから再利用できる
        std::array<std::vector<std::uint32_t>, DX12_FRAME_COUNT> m_releasedRows; // その枠を次に書くとき空にする行。メインだけが触る
        std::mutex m_mutex;                                 // m_writeIndex の更新、m_readIndex、m_stopRequested を保護
        std::condition_variable m_cv;                       // 枠の引き渡しと消化完了をメインとレンダーの双方へ通知
        std::size_t m_writeIndex = 0;                       // メインが次に書き込む枠。書き換えはメインだけがロック下で行う
        std::size_t m_readIndex = DX12_FRAME_COUNT;         // レンダーが処理中の枠。DX12_FRAME_COUNT は未処理の枠なし
        bool m_stopRequested = false;
        std::thread m_renderThread;

        CameraConstants m_gameCamera;                       // 次の SetGameCamera まで保持するゲーム描画の視点
#if HESTIA_PROFILE_COUNTERS
        std::string m_gameCameraName = "DefaultCamera";
#endif
        std::optional<DirectionalLightData> m_directionalLight; // 今フレーム最初に提出された平行光。Render で packet へ移す
        std::optional<RenderSettings> m_settings;           // 今フレームに提出された設定。Render で packet へ移す
        std::int32_t m_settingsPriority = 0;                // m_settings があるときだけ有効
        const ScreenEffect* m_toneMap = nullptr;            // AssetSystem から借用
        CameraClearMode m_cameraClearMode = CameraClearMode::ClearColor; // 次の Render だけに使い、Render ごとに ClearColor へ戻す
        const Material* m_gameBackgroundMaterial = nullptr; // 次の Render だけに使う背景 Material。AssetSystem から借用
        bool m_autoSubmitGameCamera = true;                 // Editor 構成ではゲームカメラを Editor が提出するため false
        std::uint64_t m_currentFrameNumber = 0;
        ProfileRecordMode m_currentProfileMode = ProfileRecordMode::Off;
        RenderTarget m_gameTarget;                          // Backend にはアドレスを GPU 描画先の検索キーとして渡す

        std::unique_ptr<DX12Backend> m_dx12Backend;         // 起動後はレンダースレッド専有。メインは初期化中の借用と停止後だけ直接触れる
    };
}

#endif // _GRAPHICS_SYSTEM_H_
