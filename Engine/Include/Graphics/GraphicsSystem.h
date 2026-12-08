/*=============================================================================

 File   : GraphicsSystem.h
 Desc   : GraphicsSystem クラスの宣言。Engineのグラフィックス関連の処理を管理する。

 ------------------------------------------------------------------------------

 Date   : 2026/10/08
 Author : Yokoyama Haruki

===============================================================================*/

#ifndef _GRAPHICS_SYSTEM_H_
#define _GRAPHICS_SYSTEM_H_

#include "Graphics/DX12Object.h"
#include "Graphics/Camera.h"
#include <cstddef>
#include <memory>
#include "Utility/Include/WindowsHeaders.h"
#include "Utility/Include/Math/Vector2.h"


namespace Hestia
{
    class DX12Backend;
    class Editor;

    class GraphicsSystem
    {
    public:

        /// @brief 一件の描画要求を次の Render へ提出する
        /// @note GPU Mesh が未登録の提出は描画時にスキップする
        /// @return 受付成功: true / 未初期化・容量超過・Mesh が null: false
        static bool Submit(RenderData renderData);

        /// @brief UI描画要求を次のRenderへ提出する
        /// @return 受付成功: true / 未初期化または容量超過: false
        static bool SubmitUI(UIRenderItem item);

        /// @brief 次のゲーム描画が使用する View とカメラの World 位置を設定する
        static void SetView(const Matrix4x4_SIMD& view, const Vector3& position);

        /// @brief 次の Render が使用する行ベクトル用 Projection を設定する
        static void SetProj(const Matrix4x4_SIMD& projection);

        /// @brief 次の Render が使用するカメラ背景モードを設定する
        static void SetCameraClearMode(CameraClearMode mode);

        /// @brief 次の Render が使用する Scene 共通の System Texture を設定する
        static void SetSkyTexture(AssetHandle<Texture> texture);

        /// @brief 次の Render で Game と Scene が使用する空のMaterialを設定する
        static void SetSkyMaterial(AssetHandle<Material> material);

        /// @brief 次の Render が使用する行ベクトル用 View を値で取得する
        /// @note Camera導入までの暫定取得口（スタブ）
        /// @return 初期化済み: 保持中のView / 未初期化: 単位行列
        static Matrix4x4_SIMD GetView();

        /// @brief 次の Render が使用する行ベクトル用 Projection を値で取得する
        /// @return 初期化済み: 描画サイズのアスペクト比を適用した Projection / 未初期化: 単位行列
        static Matrix4x4_SIMD GetProjection();

        /// @brief 現在適用されているゲームの描画サイズをピクセルで返す
        /// @return 未初期化時は {0, 0}
        static Vector2 GetScreenSize();

        /// @brief 描画記録の開始前に、正の整数ピクセルでゲーム描画先をリサイズする
        /// @return 成功または変更なし: true / 未初期化・無効な寸法・再作成失敗: false
        static bool ResizeScreen(Vector2 size);

        /// @brief Mesh の頂点 Stream と Index を GPU へ登録
        /// @param handle CPU Mesh と共有する Handle
        /// @param mesh 登録済み Mesh の CPU データ
        /// @note Handle と Mesh の一致、および Mesh の妥当性を実行時に確認
        /// @return 登録成功: true / 未初期化・Handle 不一致・無効な Mesh・GPU 資源作成失敗: false
        bool UploadMesh(AssetHandle<Mesh> handle, const Mesh& mesh);

        /// @brief Texture 画素を GPU へ登録
        /// @param handle CPU Texture と共有する Handle
        /// @param desc Texture の寸法・Format・Mip 情報
        /// @param pixels 先頭 Mip の画素データ
        /// @param rowPitch 1 行のバイト数
        /// @param slicePitch 画素データ全体のバイト数
        /// @note desc・pixel pointer・pitch を実行時に確認
        /// @note 復帰前に pixels を Upload Resource へコピーし、Fence 完了まで保持
        /// @return 登録成功: true / 未初期化・無効な入力・GPU 資源作成失敗: false
        bool UploadTexture(
            AssetHandle<Texture> handle,
            const TextureDesc& desc,
            const void* pixels,
            size_t rowPitch,
            size_t slicePitch);

        GraphicsSystem();
        ~GraphicsSystem();
        GraphicsSystem(const GraphicsSystem&) = delete;
        GraphicsSystem& operator=(const GraphicsSystem&) = delete;

        /// @brief Window と固定 Shader 一組を使って初期化する
        /// @param hWnd ウィンドウのハンドル
        /// @param width ウィンドウの幅
        /// @param height ウィンドウの高さ
        /// @param editor Editor 構成で初期化から終了まで借用する Editor。省略時は Scene の描画だけを行う
        /// @note 同じスレッドで初期化・資源登録・描画・終了する
        bool Initialize(HWND hWnd, int width, int height, Editor* editor = nullptr);
        void Finalize();
        void Render();

    private:
        inline static GraphicsSystem* s_instance = nullptr;

        std::vector<RenderData> m_renderQueue;
        std::vector<UIRenderItem> m_uiRenderQueue;
        CameraConstants m_gameCamera;
        CameraClearMode m_cameraClearMode = CameraClearMode::ClearColor;
        AssetHandle<Texture> m_skyTexture;
        AssetHandle<Material> m_skyMaterial;
        Vector2 m_screenSize;

        std::unique_ptr<DX12Backend> m_DX12Backend;
    };
}

#endif // _GRAPHICS_SYSTEM_H_
