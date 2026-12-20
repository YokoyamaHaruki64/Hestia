/*=============================================================================

 File   : StaticRenderSync.h
 Desc   : メインスレッドで Static の変更を集約する。

------------------------------------------------------------------------------

 Date   : 2026/12/16
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _STATIC_RENDER_SYNC_H_
#define _STATIC_RENDER_SYNC_H_

#include "API/EntityHandle.h"
#include <unordered_set>

namespace Hestia
{
    /// @brief ECS の変更通知を単一 World の PreRender まで保持する
    class StaticRenderSync
    {
    public:
        /// @brief Static の変更または解除を記録する。構造変更中でも ECS を参照しない
        static void MarkDirty(EntityHandle entity);
        /// @brief 旧 Scene の未送信差分を捨て、次の更新の先頭で全登録を解除する
        static void MarkWorldReset();
        /// @brief Transform 確定後、変更対象の最終状態だけを Graphics へ渡す
        static void PreRender();

    private:
        inline static std::unordered_set<EntityHandle, EntityHandleHash> s_dirty; // 同じフレームの複数回の変更を 1 回の送信にまとめる
        inline static bool s_reset = false;             // 次の PreRender で個別の差分より先に全解除を積む
    };
}

#endif // _STATIC_RENDER_SYNC_H_
