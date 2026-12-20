/*=============================================================================

 File   : UIProcess.h
 Desc   : Canvas更新、UIの行列更新と画像提出を定義する

------------------------------------------------------------------------------

 Date   : 2026/12/07
 Author : Yokoyama Haruki

===============================================================================*/

#ifndef _UI_PROCESS_H_
#define _UI_PROCESS_H_

#include "ECS/ECSProcessExecution.h"
#include <cstddef>
#include "API/EntityHandle.h"

namespace Hestia
{
    class Entity;
    struct Canvas;
    struct TransformCache;
    struct UITransform;
    struct UIImage;
#if HESTIA_EDITOR
    class InspectorBuilder;
    class InspectorLayout;
#endif

    class CanvasProcess
    {
    public:
        /// @brief Game描画サイズに合わせてCanvasの論理解像度と投影を更新
        static void Run(std::size_t count, const Entity* entities, Write<Canvas> canvases);

#if HESTIA_EDITOR
        /// @brief 基準解像度を編集する Inspector を定義する
        static InspectorLayout BuildInspector(InspectorBuilder builder);
#endif
    };

    class UITransformProcess
    {
    public:
        /// @brief 親の更新を先に済ませてUIのCacheを有効化
        static void Run(std::size_t count, const Entity* entities, Write<UITransform> transforms, Write<TransformCache> caches);

#if HESTIA_EDITOR
        /// @brief 親を基準とする UI の配置を編集する Inspector を定義する
        static InspectorLayout BuildInspector(InspectorBuilder builder);
#endif

        /// @brief UIのLocal設定を維持して親を付け替える
        /// @param entity Canvas以外のUI Entity
        /// @param parent 直属のUI親。空Handleで親を解除
        /// @return 付け替え可能であればtrue
        static bool SetParent(EntityHandle entity, EntityHandle parent);

        /// @brief 対象とUIの子孫を再配置対象にする
        static void MarkDirty(EntityHandle entity);

        /// @brief スクリーンスペースUIのルートCanvasを生成する
        static EntityHandle CreateCanvas();
        /// @brief UI親の下に表示要素を持たないUI Entityを即時生成する。Process の実行中は生成しない
        static EntityHandle CreateUI(EntityHandle parent);
        /// @brief UI親の下にUIImage付きのUI Entityを即時生成する。Process の実行中は生成しない
        static EntityHandle CreateUIImage(EntityHandle parent);

    private:
        // 生存中のUI親の下にUI Entityを生成し、親子リンクまで確定する。失敗時は生成を取り消す
        static EntityHandle CreateUI(EntityHandle parent, bool withImage);
        // dirtyなら親を先に更新し、親矩形とCanvasを基準にWorld行列と所属Canvasを確定する
        static void UpdateWorld(EntityHandle entity, UITransform& transform, TransformCache& cache);
    };

    class UIImageProcess
    {
    public:
        /// @brief 更新済みCanvasと行列を使って画像をフレームの描画キューへ提出
        static void Run(std::size_t count, const Entity* entities,
            Read<UITransform> transforms, Read<TransformCache> caches, Read<UIImage> images);

#if HESTIA_EDITOR
        /// @brief 画像の Asset、色、描画順を編集する Inspector を定義する
        static InspectorLayout BuildInspector(InspectorBuilder builder);
#endif
    };
}

#endif // _UI_PROCESS_H_
