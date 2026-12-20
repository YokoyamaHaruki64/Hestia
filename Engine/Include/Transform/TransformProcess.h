/*=============================================================================

 File   : TransformProcess.h
 Desc   : Transformのdirty伝播、World更新、座標変換を共有する

------------------------------------------------------------------------------

 Date   : 2026/11/05
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _TRANSFORM_PROCESS_H_
#define _TRANSFORM_PROCESS_H_

#include "ECS/ECSProcessExecution.h"
#include <cstddef>
#include <span>

#include "API/ECSProcess/TransformAPI.h"

namespace Hestia
{
    class ECSWorld;
    class ECSSystem;
    struct Transform;
    struct TransformCache;
    struct TransformHierarchy;
#if HESTIA_EDITOR
    class InspectorBuilder;
    class InspectorLayout;
#endif

    /// @brief 単一ECSSystemのTransformを処理する非所有の操作群
    class TransformProcess
    {
        friend class ECSSystem;

    public:
        /// @brief PreRenderでdirtyな行を更新する。inactiveも対象
        static void Run(size_t count, const Entity* entities, Write<Transform> transforms,
            Write<TransformCache> caches, Read<TransformHierarchy> hierarchies);

#if HESTIA_EDITOR
        /// @brief 親基準の Local TRS を編集する Inspector を定義する
        static InspectorLayout BuildInspector(InspectorBuilder builder);
#endif

        /// @brief Processが借用した列へTRSを書き込み、子孫へdirtyを伝播する
        /// @param transform 単一ECSSystemから現在借用中のTransform
        /// @param hierarchy 同じEntityの現在の親子関係
        /// @param position 有限なLocal位置
        /// @param rotation 有限なLocal Quaternion。正規化して保存する
        /// @param scale 有限なLocal拡縮
        /// @return 成功: true / ECS未接続・入力が無効: false
        /// @pre 参照は同じEntityに属し、構造変更をまたいで保持していない
        static bool SetLocalTRS(Transform& transform, const TransformHierarchy& hierarchy,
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
        /// @brief 生存中のEntityの直属の親を返す。ルートは空
        static EntityHandle GetParent(EntityHandle entity);
        /// @brief 生存中の直属の子を返す。破棄予約済みの子は含めない
        static std::vector<EntityHandle> GetChildren(EntityHandle entity);
        /// @brief ルート自身と生存中の子孫を幅優先で返す。無効なルートは空
        static std::vector<EntityHandle> GetAllHierarchy(EntityHandle root);
        /// @brief 生存中のルートを入力順に起点として、階層全体を幅優先で返す
        /// @pre 入力のルートに重複や祖先と子孫の組を含めない
        static std::vector<EntityHandle> GetAllHierarchy(std::span<const EntityHandle> roots);
        /// @brief Chunk順で生存中のルートを集める。entities指定時は全生存Handleも集める
        static void CollectRoots(std::vector<EntityHandle>& roots, std::vector<EntityHandle>* entities = nullptr);
        /// @brief 親を更新し、指定されたモードでLocal TRSとWorld Cacheを更新する
        static bool SetParent(EntityHandle entity, EntityHandle parent, ParentMode mode);

    private:
        // 初期化済みECSSystemで生存中のEntityなら、そのWorldを返す
        static ECSWorld* Resolve(EntityHandle handle) noexcept;
        // Getter用に生存中Entityの所属Worldを返す。不在時は記録してassertで止める
        static ECSWorld* ResolveForGet(EntityHandle entity);
        // Setter用に生存中Entityの所属Worldを返す。不在時は記録してnullptrを返す
        static ECSWorld* ResolveForSet(EntityHandle entity);
        // 自身と生存中の3D子孫のWorld Cacheを無効にする
        static void MarkWorldDirty(ECSWorld& world, Transform& transform,
            const TransformHierarchy& hierarchy);
        // dirtyなら親のWorldを先に確定し、Local行列と合成してCacheを更新する
        static void UpdateWorld(ECSWorld& world, EntityHandle handle, Transform& transform,
            TransformCache& cache, const TransformHierarchy& hierarchy);
        // HandleのWorld行列を必要に応じて更新して返す。Transformがなければ単位行列
        static const Matrix4x4_SIMD& EnsureWorld(ECSWorld& world, EntityHandle handle);
        // 拡縮の影響を受けないよう、Local回転を親まで合成したWorld回転を返す
        static Quaternion WorldRotation(ECSWorld& world, EntityHandle handle);
        // Local拡縮に親の変換が各軸へ与える倍率を掛けたWorld拡縮を返す
        static Vector3 WorldScale(ECSWorld& world, EntityHandle handle);
        // Local回転の基底へ親の変換を適用したときの各軸の符号付き倍率を返す
        static Vector3 ScaleFactors(ECSWorld& world, EntityHandle parent,
            const Quaternion& localRotation, const Quaternion& worldRotation);
        // 親のWorld行列でWorld位置をLocal位置へ逆変換する。不安定・格納不能ならfalse
        static bool TryLocalPosition(const Matrix4x4_SIMD& parentWorld,
            const Vector3& worldPosition, Vector3& localPosition);
        // TRS一式を検証してLocalの正本へ書き込み、子孫までdirtyにする
        static bool WriteLocal(ECSWorld& world, Transform& transform,
            const TransformHierarchy& hierarchy, const Vector3& position,
            const Quaternion& rotation, const Vector3& scale);
        // 指定した親を基準にWorld TRSをLocal TRSへ変換して書き込む。変換不能なら何も変えない
        static bool WriteWorld(ECSWorld& world, EntityHandle parent, Transform& transform,
            const TransformHierarchy& hierarchy, const Vector3& position,
            const Quaternion& rotation, const Vector3& scale);
        // アフィン行列をWorld TRSへ近似分解する。潰れた軸はfallbackの回転から補う
        static bool DecomposeWorld(const Matrix4x4_SIMD& matrix,
            const Quaternion& fallback, Vector3& position, Quaternion& rotation, Vector3& scale);
    };

    // Test用のProcess。Transformを回転させるだけで、子孫への伝播は行わない
    void MoveTransform(size_t count, const Entity* entities, Write<Transform> transforms);

}

#endif // _TRANSFORM_PROCESS_H_
