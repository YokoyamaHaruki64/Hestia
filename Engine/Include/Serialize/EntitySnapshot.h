/*=============================================================================

 File   : EntitySnapshot.h
 Desc   : Entity 階層の保存データの取得と構築、Prefab の展開を定義する。

------------------------------------------------------------------------------

 Date   : 2026/12/20
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _ENTITY_SNAPSHOT_H_
#define _ENTITY_SNAPSHOT_H_

#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "Engine/Include/API/AssetTypes.h"
#include "Engine/Include/API/EntityHandle.h"
#include "GameCore/Include/API/GameRuntimeAPI.h"
#include "Serialize/SerializedEntity.h"
#include "Utility/Include/Math/Quaternion.h"
#include "Utility/Include/Math/Vector3.h"

namespace Hestia
{
    struct Prefab;

    /// @brief Scene の Entity 展開後に復元する Script。保存データは Scene から借用する。
    struct SceneScriptAttachment
    {
        EntityHandle entity;
        const SerializedScript* script;
    };

    /// @brief Entity 階層の保存データの取得と構築、Prefab の展開
    /// @note ECS の公開操作と Transform の操作だけで組み立てる。ECS は保存形式と Prefab と Script を知らない
    class EntitySnapshot
    {
    public:
        /// @brief ルートと子孫の Component 構成と保存フィールドを取得する。破棄予約済みの子とその配下は除く
        /// @param scripts 各ノードに付ける Script の保存データ
        /// @return 取得したスナップショット。取得できない場合はログを出して空
        static std::optional<SerializedEntity> Capture(EntityHandle root, const SerializedScriptsByEntity& scripts);

        /// @brief Engine が所有する GameRuntime の照会を、利用期間だけ借用する
        static void BindScriptAttachmentQuery(void* runtime, ScriptAttachmentQuery query) noexcept;
        /// @brief 対象 Entity の Script の型参照と、必要なら保存用のフィールド差分を取得する
        static std::optional<SerializedScriptsByEntity> QueryScriptAttachments(std::span<const EntityHandle> entities,
            ScriptQueryMode mode = ScriptQueryMode::AttachmentsOnly);

        /// @brief ECS に触らずに、Component 名とフィールドの値を Registry と照合する
        /// @return 全ノードが登録済みの Component と変換できる値だけを持つ: true / それ以外: false（理由を Error で記録する）
        static bool Validate(std::span<const SerializedEntity> roots);

        /// @brief 全ルートを展開し、新しい Handle と Script 型の対応を返す
        /// @param parents 空なら全ルートを World の直下へ置く。指定する場合はルートと同数
        /// @return 全ルートの展開に成功: true / 失敗: false（展開済みのルートは破棄予約する）
        static bool Instantiate(std::span<const SerializedEntity> roots, std::vector<SceneScriptAttachment>& scripts,
            std::span<const EntityHandle> parents = {}, InstantiatedEntityHierarchies* result = nullptr);

        /// @brief Prefab を即時展開し、ルートの Handle を返す。失敗時は無効 Handle
        static EntityHandle Instantiate(const Prefab& prefab);
        static EntityHandle Instantiate(AssetHandle<Prefab> handle);
        /// @brief 展開するルートの Local TRS を指定する
        static EntityHandle Instantiate(const Prefab& prefab,
            const Vector3& position, const Quaternion& rotation, const Vector3& scale);
        static EntityHandle Instantiate(AssetHandle<Prefab> handle,
            const Vector3& position, const Quaternion& rotation, const Vector3& scale);

    private:
        // 1 Entity の Component 構成と保存フィールドを取得する
        static std::optional<SerializedEntity> CaptureEntity(EntityHandle handle);
        // Prefab のルートを展開し、Static の不変条件を整える
        static EntityHandle InstantiatePrefab(const Prefab& prefab,
            const Vector3* position, const Quaternion* rotation, const Vector3* scale);
        // 保存データの 1 ノードとその子孫を生成する。失敗時は生成した部分木を破棄予約する
        static EntityHandle InstantiateNode(const SerializedEntity& source, EntityHandle parent,
            const Vector3* position = nullptr, const Quaternion* rotation = nullptr, const Vector3* scale = nullptr,
            std::vector<SceneScriptAttachment>* sceneScripts = nullptr, std::vector<EntityHandle>* entities = nullptr);
        // 理由を記録し、生成済みの部分木を破棄予約して無効 Handle を返す
        static EntityHandle FailNode(EntityHandle handle, std::string_view reason);
        // 親から順に確認し、Dynamic な祖先の下に残った StaticTag を取り除く
        static bool NormalizeStaticHierarchy(EntityHandle root);

        inline static void* s_scriptRuntime = nullptr;                      // Engine が所有する GameRuntime の借用
        inline static ScriptAttachmentQuery s_scriptQuery = nullptr;        // GameRuntime の Script の照会。未接続なら nullptr
    };
}

#endif // _ENTITY_SNAPSHOT_H_
