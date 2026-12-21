/*=============================================================================

 File   : TransformProcess.h
 Desc   : Transformのdirty伝播、World更新、座標変換を共有する

------------------------------------------------------------------------------

 Date   : 2026/11/05
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _TRANSFORM_PROCESS_H_
#define _TRANSFORM_PROCESS_H_

#include "ECS/Component.h"
#include "ECS/ECSProcessExecution.h"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

#include "API/ECSProcess/TransformAPI.h"

namespace Hestia
{
    class ECSSystem;
    struct Transform;
    struct TransformCache;
    struct TransformVersion;
    struct TransformHierarchy;
#if HESTIA_EDITOR
    class InspectorBuilder;
    class InspectorLayout;
#endif

    /// @brief 単一ECSSystemのTransformを処理する非所有の操作群
    class TransformProcess
    {

    public:
        // RunはWithout<StaticTag>で実行対象をDynamicに絞るが、所属はStaticも含める（StaticでもInspectorに出す）
        using Components = ComponentList<Transform, TransformCache, TransformVersion, TransformHierarchy>;

        static constexpr std::uint32_t PARALLEL_GRAIN = 16;    // 1ジョブあたりのChunk数

        /// @brief PreRenderでDynamicのdirtyな行を更新する。inactiveも対象。Chunk単位で並列に呼ばれる
        /// @details 親がCleanでDirtyな行を起点に、子孫を他のChunkの行も含めて更新する。Staticの行は変更時に確定済み
        static void Run(size_t count, const Entity* entities, Write<Transform> transforms,
            Write<TransformCache> caches, Write<TransformVersion> versions, Read<TransformHierarchy> hierarchies,
            Without<StaticTag>);

        /// @brief Staticの行なら、自分とStaticの子孫のWorld行列をその場で確定して通知する。Dynamicなら何もしない
        /// @details Dynamicの子はDirtyのまま残し、次のRunに任せる。StaticTagを直接付ける経路（展開・Undo）も付けた後に呼ぶ
        static void SettleStatic(EntityHandle entity);

#if HESTIA_EDITOR
        /// @brief 親基準の Local TRS を編集する Inspector を定義する
        static InspectorLayout BuildInspector(InspectorBuilder builder);
#endif

        /// @brief 借用した列へTRSを書き込み、子孫へdirtyを伝播する。Staticならその場で確定する
        /// @param entity transformとhierarchyを持つEntity
        /// @param transform 単一ECSSystemから現在借用中のTransform
        /// @param hierarchy 同じEntityの現在の親子関係
        /// @param position 有限なLocal位置
        /// @param rotation 有限なLocal Quaternion。正規化して保存する
        /// @param scale 有限なLocal拡縮
        /// @return 成功: true / ECS未接続・入力が無効: false
        /// @pre 参照は同じEntityに属し、構造変更をまたいで保持していない
        static bool SetLocalTRS(EntityHandle entity, Transform& transform, const TransformHierarchy& hierarchy,
            const Vector3& position, const Quaternion& rotation, const Vector3& scale);

        // 以下は Game の Transform テーブル（CreateTransformAPI）と保存・Editor が共有する Entity 単位の操作
        // Getter は生存中の Entity を前提とし、不在なら記録して assert で止める（assert 無効時は既定値）
        // Setter は不在・非有限の入力を記録して false を返す
        static bool IsValid(EntityHandle entity) noexcept;
        static Vector3 GetLocalPosition(EntityHandle entity);
        static Quaternion GetLocalRotation(EntityHandle entity);
        static Vector3 GetLocalScale(EntityHandle entity);
        static bool SetLocalPosition(EntityHandle entity, const Vector3& position);
        static bool SetLocalRotation(EntityHandle entity, const Quaternion& rotation);
        static bool SetLocalScale(EntityHandle entity, const Vector3& scale);
        static Matrix4x4_SIMD GetWorldMatrix(EntityHandle entity);
        static Vector3 GetWorldPosition(EntityHandle entity);
        static Quaternion GetWorldRotation(EntityHandle entity);
        static Vector3 GetWorldForward(EntityHandle entity);
        static Vector3 GetWorldUp(EntityHandle entity);
        static Vector3 GetWorldRight(EntityHandle entity);
        static Vector3 GetWorldScale(EntityHandle entity);
        static bool SetWorldPosition(EntityHandle entity, const Vector3& position);
        static bool SetWorldRotation(EntityHandle entity, const Quaternion& rotation);
        static bool SetWorldScale(EntityHandle entity, const Vector3& scale);
        static bool SetWorldMatrix(EntityHandle entity, const Matrix4x4_SIMD& matrix);
        static bool Translate(EntityHandle entity, const Vector3& delta, Space space);
        static bool Rotate(EntityHandle entity, const Quaternion& delta, Space space);
        static bool Scale(EntityHandle entity, const Vector3& factor);
        /// @brief 生存中の直属の子を返す。破棄予約済みの子は含めない
        static std::vector<EntityHandle> GetChildren(EntityHandle entity);
        /// @brief Staticの付け外しを、親子の不変条件（Staticの親は必ずStatic）を保つよう波及させる
        /// @details ONは対象・祖先・子孫をStaticに、OFFは対象・子孫をDynamicにする
        /// @return 変更したEntityの一覧（変更なしは空）。無効な対象・構造変更中・不変条件を保てない場合はnullopt
        static std::optional<std::vector<EntityHandle>> SetStatic(EntityHandle entity, bool isStatic);
        /// @brief SetStaticが変えるEntityを集める。Editorの履歴が適用前に記録する
        static std::vector<EntityHandle> CollectStaticChanges(EntityHandle entity, bool isStatic);
        /// @brief 集めた一覧どおりにStaticを付け外す。記録外の親子へ波及させずに不変条件を保てる場合だけ適用する
        static bool ApplyStaticChanges(std::span<const EntityHandle> entities, bool isStatic);
        /// @brief 親を更新し、指定されたモードでLocal TRSとWorld Cacheを更新する
        static bool SetParent(EntityHandle entity, EntityHandle parent, ParentMode mode);

    private:
        // Setterが1回のHandle検索で解決した、生存中の3Dの行。構造変更をまたいで保持しない
        struct Row
        {
            Transform* transform;
            const TransformHierarchy* hierarchy;
            bool isStatic;
        };

        // 生存中で破棄予約されていないEntityならtrue
        static bool Resolve(EntityHandle handle) noexcept;
        // Getter用に生存を確かめる。不在時は記録してassertで止める
        static bool ResolveForGet(EntityHandle entity);
        // Setter用に、生存中の行を1回のHandle検索で解決する。不在時は記録して空を返す
        static std::optional<Row> ResolveForSet(EntityHandle entity);
        // 自身と生存中の3D子孫のWorld Cacheを無効にする
        static void MarkWorldDirty(Transform& transform,
            const TransformHierarchy& hierarchy);
        // dirtyなら親のWorldを先に確定し、Local行列と合成してCacheを更新し世代を進める。直列でだけ使う
        static void UpdateWorld(EntityHandle handle, Transform& transform,
            TransformCache& cache, TransformVersion& version, const TransformHierarchy& hierarchy);
        // Runの起点から、自分と子孫を親のWorldと合成して更新し、子→親の順にCleanにする
        static void UpdateSubtree(Transform& transform, TransformCache& cache, TransformVersion& version,
            const TransformHierarchy& hierarchy, const Matrix4x4_SIMD* parentWorld);
        // HandleのWorld行列を必要に応じて更新して返す。Transformがなければ単位行列
        static const Matrix4x4_SIMD& EnsureWorld(EntityHandle handle);
        // 拡縮の影響を受けないよう、Local回転を親まで合成したWorld回転を返す
        static Quaternion WorldRotation(EntityHandle handle);
        // Local拡縮に親の変換が各軸へ与える倍率を掛けたWorld拡縮を返す
        static Vector3 WorldScale(EntityHandle handle);
        // Local回転の基底へ親の変換を適用したときの各軸の符号付き倍率を返す
        static Vector3 ScaleFactors(EntityHandle parent,
            const Quaternion& localRotation, const Quaternion& worldRotation);
        // 親のWorld行列でWorld位置をLocal位置へ逆変換する。不安定・格納不能ならfalse
        static bool TryLocalPosition(const Matrix4x4_SIMD& parentWorld,
            const Vector3& worldPosition, Vector3& localPosition);
        // TRS一式を検証してLocalの正本へ書き込み、子孫までdirtyにする。Staticならその場で確定する
        static bool WriteLocal(EntityHandle entity, const Row& row, const Vector3& position,
            const Quaternion& rotation, const Vector3& scale);
        // 指定した親を基準にWorld TRSをLocal TRSへ変換して書き込む。変換不能なら何も変えない
        static bool WriteWorld(EntityHandle entity, const Row& row, EntityHandle parent,
            const Vector3& position, const Quaternion& rotation, const Vector3& scale);
        // アフィン行列をWorld TRSへ近似分解する。潰れた軸はfallbackの回転から補う
        static bool DecomposeWorld(const Matrix4x4_SIMD& matrix,
            const Quaternion& fallback, Vector3& position, Quaternion& rotation, Vector3& scale);
    };


}

#endif // _TRANSFORM_PROCESS_H_
