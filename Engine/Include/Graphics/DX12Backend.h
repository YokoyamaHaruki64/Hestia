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
#include "Graphics/Camera.h"
#include "Graphics/SkyRenderPass.h"

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "dxguid.lib")

namespace Hestia
{
    class Editor;

    /// @brief GraphicsSystem からの要求を受け、各機能クラスの初期化順と連携を管理する。
    class DX12Backend
    {
        bool m_IsInitialized = false;
        HWND m_window = nullptr;
        SIZE m_clientSize{};
        bool m_drawGame = false;
        bool m_presentMain = false;
        DX12Device m_device;
        DX12Descriptors m_descriptors;
        DX12Presentation m_presentation;
        DX12Resources m_resources;
        DX12Pipelines m_pipelines;
        DX12Frames m_frames;
#if HESTIA_EDITOR
        Editor* m_editor = nullptr; // Engine が所有する Editor を初期化成功から終了まで借用する
        D3D12_GPU_DESCRIPTOR_HANDLE m_gameSrv{};
        D3D12_GPU_DESCRIPTOR_HANDLE m_sceneSrv{};
        bool m_drawScene = false;
#endif
        std::vector<std::unique_ptr<IRenderPass>> m_passes;
        CameraClearMode m_cameraClearMode = CameraClearMode::ClearColor;
        AssetHandle<Material> m_skyMaterial;
        std::vector<RenderData> m_submissions;
        std::vector<UIRenderItem> m_uiSubmissions;

    public:
        static constexpr size_t MAX_DRAW_COUNT = 1000000;

        DX12Backend() = default;
        ~DX12Backend()
        {
            Finalize();
        };

        bool Initialize(HWND hWnd, int width, int height, Editor* editor = nullptr);
        void Finalize();
        void Update();
        bool ResizeScreen(int width, int height);

        /// @brief 描画先の表示状態とカメラ定数を確定してフレームの記録を開始する
        bool BeginDraw(std::vector<RenderData>& renderData, std::vector<UIRenderItem>& uiRenderData, const Matrix4x4_SIMD& view,
            const Matrix4x4_SIMD& projection, const Vector3& position = {});

        /// @brief SkyのTexture、背景モード、Materialを指定してフレームの記録を開始する
        bool BeginDraw(std::vector<RenderData>& renderData, std::vector<UIRenderItem>& uiRenderData, const Matrix4x4_SIMD& view,
            const Matrix4x4_SIMD& projection, const Vector3& position, AssetHandle<Texture> skyTexture,
            CameraClearMode clearMode, AssetHandle<Material> skyMaterial = {});

        /// @brief UI提出を持たない描画呼び出しを開始する
        bool BeginDraw(std::vector<RenderData>& renderData, const Matrix4x4_SIMD& view,
            const Matrix4x4_SIMD& projection, const Vector3& position = {});

        /// @brief UI提出を持たない Sky 描画呼び出しを開始する
        bool BeginDraw(std::vector<RenderData>& renderData, const Matrix4x4_SIMD& view,
            const Matrix4x4_SIMD& projection, const Vector3& position, AssetHandle<Texture> skyTexture,
            CameraClearMode clearMode, AssetHandle<Material> skyMaterial = {});

        void Draw();
        void EndDraw();

        /// @brief CPU Mesh の Stream と Index を Default Heap Buffer へ登録
        /// @param handle CPU Mesh と共有する Handle
        /// @param mesh 登録する Mesh の Stream と Index
        /// @note Handle、Mesh 内容、重複登録を実行時に確認する
        /// @return 成功: true / 無効または不一致 Handle・不正 Mesh・重複 Handle・GPU 作成失敗: false
        bool UploadMesh(AssetHandle<Mesh> handle, const Mesh& mesh);

        /// @brief RGBA8 Texture を作成して画素を同じ Direct Queue へ送信
        /// @param handle CPU Texture と共有する Handle
        /// @param desc 画像寸法、Format、Mip 数
        /// @param pixels 先頭 Mip の画素データ
        /// @param rowPitch 1 行のバイト数
        /// @param slicePitch 画素データ全体のバイト数
        /// @return 成功: true / 無効 Handle・不正 pitch・未初期化・重複 Handle・GPU 作成失敗: false
        /// @note 復帰前に画素を Upload Resource へコピーし、Fence 完了まで同 Resource を保持
        bool UploadTexture(
            AssetHandle<Texture> handle,
            const TextureDesc& desc,
            const void* pixels,
            size_t rowPitch,
            size_t slicePitch);

        ID3D12GraphicsCommandList* GetCommandList()
        {
            return m_frames.GetCommandList();
        }

        ID3D12Device* GetDevice()
        {
            return m_device.GetDevice();
        }

    private:
        void RecordView(DX12View view);

    };
}

#endif // _DX12_BACKEND_H_
