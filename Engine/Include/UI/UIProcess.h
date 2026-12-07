/*=============================================================================

 File   : UIProcess.h
 Desc   : Canvas更新、UIの行列更新と画像提出を定義する

------------------------------------------------------------------------------

 Date   : 2026/12/07
 Author : Yokoyama Haruki

===============================================================================*/

#ifndef _UI_PROCESS_H_
#define _UI_PROCESS_H_

#include <cstddef>
#include "API/EntityHandle.h"

namespace Hestia
{
    class Entity;
    struct Canvas;
    struct TransformCache;
    struct UITransform;
    struct UIImage;

    class CanvasProcess
    {
    public:
        /// @brief Game描画サイズに合わせてCanvasの論理解像度と投影を更新
        static void Run(std::size_t count, const Entity* entities, Canvas* canvases);
    };

    class UITransformProcess
    {
    public:
        /// @brief 親の更新を先に済ませてUIのCacheを有効化
        static void Run(std::size_t count, const Entity* entities, UITransform* transforms, TransformCache* caches);

        /// @brief UIのLocal設定を維持して親を付け替える
        /// @param entity Canvas以外のUI Entity
        /// @param parent 直属のUI親。空Handleで親を解除
        /// @return 付け替え可能であればtrue
        static bool SetParent(EntityHandle entity, EntityHandle parent);

        /// @brief 対象とUIの子孫を再配置対象にする
        static void MarkDirty(EntityHandle entity);

    private:
        static void UpdateWorld(EntityHandle entity, UITransform& transform, TransformCache& cache);
    };

    class UIImageProcess
    {
    public:
        /// @brief 更新済みCanvasと行列を使って画像をフレームの描画キューへ提出
        static void Run(std::size_t count, const Entity* entities,
            const UITransform* transforms, const TransformCache* caches, const UIImage* images);
    };
}

#endif // _UI_PROCESS_H_
