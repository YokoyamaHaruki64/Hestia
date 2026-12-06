/*=============================================================================

 File   : SceneWindow.cpp
 Desc   : Editor 専用のカメラから現在の World を表示する

------------------------------------------------------------------------------

 Date   : 2026/12/06
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Editor/Panel/SceneWindow.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace Hestia
{
    void SceneWindow::Draw(std::uint64_t textureId)
    {
        m_request.reset();
        if (Begin(ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
        {
            // Scene は内容領域のアスペクト比をそのまま使う
            const auto available = ImGui::GetContentRegionAvail();
            const auto maxSize = static_cast<float>(D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION);
            const Vector2 size{ std::floor(std::min(available.x, maxSize)),
                std::floor(std::min(available.y, maxSize)) };
            if (size.x >= 1.0f && size.y >= 1.0f)
            {
                // 映像が得られる前も、画像と同じ領域でカメラ入力を受け付ける
                const auto origin = ImGui::GetCursorScreenPos();
                UpdateCamera(ImGui::IsWindowHovered() &&
                    ImGui::IsMouseHoveringRect(origin, { origin.x + size.x, origin.y + size.y }));

                const auto view = Matrix4x4_SIMD::LookToLH(Vector3_SIMD::Load(m_position),
                    Vector3_SIMD::Load(m_rotation.Forward()), Vector3_SIMD::Load(m_rotation.Up()));
                const auto projection = Matrix4x4_SIMD::PerspectiveFovLH(0.8f, size.x / size.y, 0.2f, 1600.0f);
                m_request = SceneViewRequest{ size, ImGui::GetWindowViewport()->ID, { view, projection, m_position } };
                if (textureId)
                    ImGui::Image(static_cast<ImTextureID>(textureId), { size.x, size.y });
            }
        }
        if (!m_request)
            m_dragButton = -1;
        ImGui::End();
    }

    void SceneWindow::UpdateCamera(bool hovered)
    {
        constexpr float rotationSensitivity = 0.003f;
        constexpr float panSensitivity = 0.5f;
        constexpr float dollySensitivity = 2.0f;
        constexpr float wheelDistance = 50.0f;
        constexpr float moveSpeed = 100.0f;
        constexpr float fastMoveMultiplier = 10.0f;
        constexpr float pitchLimit = 89.0f * std::numbers::pi_v<float> / 180.0f;

        // ホイールは画像領域の上で、ボタンを押さずに前後移動できる
        const auto& io = ImGui::GetIO();
        if (hovered && io.MouseWheel != 0.0f)
            m_position += m_rotation.Forward() * (io.MouseWheel * wheelDistance);

        // 画像内で押したボタンを保持し、範囲外でも解放かフォーカス喪失まで追う
        if (m_dragButton != -1 && (!ImGui::IsMouseDown(m_dragButton) || !ImGui::IsWindowFocused()))
            m_dragButton = -1;
        if (m_dragButton == -1)
        {
            if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right))
                m_dragButton = ImGuiMouseButton_Right;
            else if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Middle))
                m_dragButton = ImGuiMouseButton_Middle;
            if (m_dragButton != -1)
                ImGui::SetWindowFocus();
            return;
        }

        // 中ドラッグと Alt＋右ドラッグは、カメラのローカル軸に沿って移動する
        if (m_dragButton == ImGuiMouseButton_Middle)
        {
            m_position += (m_rotation.Up() * io.MouseDelta.y - m_rotation.Right() * io.MouseDelta.x) * panSensitivity;
            return;
        }
        if (io.KeyAlt)
        {
            m_position -= m_rotation.Forward() * (io.MouseDelta.y * dollySensitivity);
            return;
        }

        // World の上軸で水平回転し、カメラの右軸で上下を向く
        if (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f)
        {
            const auto yaw = Quaternion::FromAxisAngle(Vector3::Up(), io.MouseDelta.x * rotationSensitivity);
            const auto orientation = m_rotation * yaw;
            const float pitch = std::asin(std::clamp(orientation.Forward().y, -1.0f, 1.0f));
            const float nextPitch = std::clamp(pitch - io.MouseDelta.y * rotationSensitivity, -pitchLimit, pitchLimit);
            m_rotation = (orientation * Quaternion::FromAxisAngle(orientation.Right(), pitch - nextPitch)).Normalized();
        }

        // 斜めの入力も同じ速度に揃え、Editor の実経過時間で移動する
        const float forward = static_cast<float>(ImGui::IsKeyDown(ImGuiKey_W) - ImGui::IsKeyDown(ImGuiKey_S));
        const float right = static_cast<float>(ImGui::IsKeyDown(ImGuiKey_D) - ImGui::IsKeyDown(ImGuiKey_A));
        if (forward != 0.0f || right != 0.0f)
        {
            const auto direction = m_rotation.Forward() * forward + m_rotation.Right() * right;
            const float speed = io.KeyShift ? moveSpeed * fastMoveMultiplier : moveSpeed;
            m_position += direction.Normalized() * (speed * io.DeltaTime);
        }
    }
}
