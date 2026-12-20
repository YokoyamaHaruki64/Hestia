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

#include "ECSComponents/Transform/TransformData.h"

namespace Hestia
{
    /// @brief TransformHierarchyの親子関係を読み、リンクを更新する。ECSの公開操作だけを使う
    class EntityHierarchy
    {
    public:
        /// @brief 生存中のEntityの直属の親を返す。ルートや無効なEntityは空
        static EntityHandle GetParent(EntityHandle entity);
        /// @brief 直属の子リンクを借用する。破棄予約済みの子はリンク解除まで含む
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

        /// @brief 親子関係を検証してリンクを更新する。Dynamicな親へ移すときは部分木のStaticを解除する
        /// @return 更新成功: true / リンク設定不可: false
        static bool SetParent(EntityHandle entity, EntityHandle parent);
        /// @brief 対象と親の有効性・循環を検証し、確定時に確保が起きないよう子一覧の容量を準備する
        static bool PrepareParentChange(EntityHandle entity, EntityHandle parent);
        /// @brief 必要ならStaticを解除してからリンクを確定する。Prepare成功後に呼ぶ
        /// @return 成功: true / Staticを解除できない: false（リンクは変えない）
        static bool CommitParentChange(EntityHandle entity, EntityHandle parent);
        /// @brief 旧親から外して新親の子一覧へ加え、子の親Handleを更新する。Prepare成功後に呼ぶ
        static void LinkParent(EntityHandle entity, EntityHandle parent);
        /// @brief 破棄予約済みEntityの親リンクを解除する。ECSの実体の解放前に呼ばれる
        static void UnlinkDestroyed(std::span<const EntityHandle> entities);

    private:
        // 親の子一覧からentityを取り除く。子側の親Handleは変更しない
        static void UnlinkFromParent(EntityHandle entity, EntityHandle parent);
    };
}

#endif // _ENTITY_HIERARCHY_H_
