/*=============================================================================

 File   : VolumeProcess.h
 Desc   : 使うVolumeを選び、設定をGraphicsへ提出する

------------------------------------------------------------------------------

 Date   : 2026/12/24
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _VOLUME_PROCESS_H_
#define _VOLUME_PROCESS_H_

#include <cstddef>
#include <string_view>

#include "ECS/ECSProcessExecution.h"
#include "ECSComponents/Rendering/Volume.h"

namespace Hestia
{
    class Entity;
#if HESTIA_EDITOR
    class InspectorBuilder;
    class InspectorLayout;
#endif

    class VolumeProcess
    {
    public:
        /// @brief 有効な Volume から priority が一番大きいものを選び、設定を Graphics へ提出する
        static void Run(std::size_t count, const Entity* entities, Read<Volume> volumes);

        // 以下は Game の Volume テーブル（CreateVolumeAPI）へ渡す Entity 単位の操作
        static bool IsValid(EntityHandle entity) noexcept;
        static bool SetPriority(EntityHandle entity, std::int32_t priority) noexcept;
        static bool SetAmbient(EntityHandle entity, const HDRColor& color) noexcept;
        static bool SetEffectEnabled(EntityHandle entity, std::string_view effect, bool enabled) noexcept;
        /// @brief 一覧に入っている効果の値を変える。ToneMap は "ToneMap" で指す
        /// @return 効果か名前がない、または型が違う: false
        static bool SetEffectProperty(EntityHandle entity, std::string_view effect, std::string_view name,
            const MaterialPropertyValue& value);
        /// @return 効果か名前がない: false。変えていない値は既定値を返す
        static bool GetEffectProperty(EntityHandle entity, std::string_view effect, std::string_view name,
            MaterialPropertyValue& value);

#if HESTIA_EDITOR
        /// @brief 間接光の設定と、効果の一覧の追加・削除・並べ替え・値の編集を定義する
        static InspectorLayout BuildInspector(InspectorBuilder builder);
#endif
    };
}

#endif // _VOLUME_PROCESS_H_
