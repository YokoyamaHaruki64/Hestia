/*=============================================================================

 File   : SceneWindow.h
 Desc   : Editor 専用のカメラから現在の World を表示する

------------------------------------------------------------------------------

 Date   : 2026/12/06
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _SCENE_WINDOW_H_
#define _SCENE_WINDOW_H_

#include "Editor/Panel/EditorWindow.h"
#include "Editor/Profiler/ViewStatsOverlay.h"
#include <cstdint>
#include <optional>
#include "Graphics/Camera.h"
#include "Utility/Include/Math/Quaternion.h"
#include "Utility/Include/Math/Vector2.h"

namespace Hestia
{
    /// @brief SceneWindow が次の描画へ渡すサイズ、表示先、カメラ定数
    struct SceneViewRequest
    {
        Vector2 m_size;
        unsigned int m_viewportId;
        CameraConstants m_camera;
    };

    /// @brief Editor 専用のカメラから現在の World を表示する
    class SceneWindow : public EditorWindow
    {
    public:
        SceneWindow() : EditorWindow(EditorWindowKind::Scene, "Scene") {}
        /// @brief Scene を表示し、入力を次の描画要求に反映する
        void Draw(std::uint64_t textureId, const RenderTarget* target);
        bool IsStatsEnabled() const { return m_stats.IsEnabled(); }
        const std::optional<SceneViewRequest>& GetRequest() const noexcept { return m_request; }
        bool HasCameraInput() const noexcept { return m_dragButton != -1; }

    private:
        void UpdateCamera(bool hovered);

        ViewStatsOverlay m_stats;

        Vector3 m_position{ 440.0f, 275.0f, -820.0f };
        Quaternion m_rotation = Quaternion::LookRotation(-m_position);
        std::optional<SceneViewRequest> m_request;
        int m_dragButton = -1;
    };
}

#endif // _SCENE_WINDOW_H_
