/*=============================================================================

 File   : EntityHierarchy.h
 Desc   : TransformHierarchyの親子関係を操作・走査する

------------------------------------------------------------------------------

 Date   : 2026/12/07
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _ENTITY_HIERARCHY_H_
#define _ENTITY_HIERARCHY_H_

#include <span>
#include <vector>

#include "Transform/TransformData.h"

namespace Hestia
{
    class ECSWorld;
    class ECSSystem;

    /// @brief TransformHierarchyの親子関係を共通に操作する
    class EntityHierarchy
    {
        friend class TransformProcess;
        friend class ECSSystem;

    public:
        /// @brief 生存中のEntityの直属の親を返す。ルートや無効なEntityは空
        static EntityHandle GetParent(EntityHandle entity);
        /// @brief 直属の子リンクを借用する
        /// @note 親子関係の変更やECSの構造変更をまたいで保持しない
        static std::span<const EntityHandle> GetChildren(EntityHandle entity);
        /// @brief ルート自身と生存中の子孫を幅優先で返す。無効なルートは空
        static std::vector<EntityHandle> GetAllHierarchy(EntityHandle root);
        /// @brief 生存中のルートを入力順に起点として、階層全体を幅優先で返す
        /// @pre 入力のルートに重複や祖先と子孫の組を含めない
        static std::vector<EntityHandle> GetAllHierarchy(std::span<const EntityHandle> roots);
        /// @brief Chunk順で生存中のルートを集める。entities指定時は全生存Handleも集める
        static void CollectRoots(std::vector<EntityHandle>& roots,
            std::vector<EntityHandle>* entities = nullptr);

        /// @brief 親子関係を検証してリンクを更新する
        /// @return 更新成功: true / リンク設定不可: false
        static bool SetParent(ECSWorld& world, EntityHandle entity, EntityHandle parent);
        /// @brief 破棄予約済みEntityの親リンクを解除する
        static void UnlinkDestroyed(ECSWorld& world, std::span<const EntityHandle> entities);

    private:
        // 対象と親の有効性・循環を検証し、確定時に確保が起きないよう子一覧の容量を準備する
        static bool PrepareParentChange(ECSWorld& world, EntityHandle entity, EntityHandle parent);
        // 必要ならStaticTagを解除してからリンクを確定する。Prepare成功後に呼ぶ
        static bool CommitParentChange(ECSWorld& world, EntityHandle entity, EntityHandle parent);
        // 旧親から外して新親の子一覧へ加え、子の親Handleを更新する
        static void LinkParent(ECSWorld& world, EntityHandle entity, EntityHandle parent);
        // 指定World上でルートから生存中の子孫を幅優先に集める
        static std::vector<EntityHandle> GetAllHierarchy(ECSWorld& world, std::span<const EntityHandle> roots);
        // 指定World上で生存中Entityの親を返す
        static EntityHandle GetParent(ECSWorld& world, EntityHandle entity);
        // 親の子一覧からentityを取り除く。子側の親Handleは変更しない
        static void UnlinkFromParent(ECSWorld& world, EntityHandle entity, EntityHandle parent);
    };
}

#endif // _ENTITY_HIERARCHY_H_
