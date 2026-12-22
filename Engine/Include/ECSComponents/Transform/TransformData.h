/*=============================================================================

 File   : TransformData.h
 Desc   : 必須Transformの正本、描画用Cache、親子関係を保持する

------------------------------------------------------------------------------

 Date   : 2026/11/05
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _TRANSFORM_DATA_H_
#define _TRANSFORM_DATA_H_

#include <cstdint>
#include <vector>

#include "Utility/Include/Math/H_SIMDMath.h"
#include "API/ECSProcess/TransformAPI.h"
#include "ECSProcess/Transform/TransformProcess.h"
#include "ECS/Entity.h"
#include "Engine/Include/API/SerializeFields.h"

namespace Hestia
{
    /// @brief TransformCacheの更新状態
    /// @note TransformProcess::Runの並列の更新中だけstd::atomic_refで読み書きし、それ以外は普通に読み書きする
    enum class TransformState : std::uint8_t
    {
        Clean,      // TransformCacheが有効
        Dirty,      // 未更新。親から伝播した印を含む。立てるときは子孫へも伝播する
        Updating,   // Runで起点を受け持つジョブが更新中
    };

    /// @brief Local TRSの正本と行列更新状態
    /// @note 書き込みはTransformProcessの操作を通し、子孫へのdirty伝播も行う
    struct Transform
    {
        Vector3 localPosition = Vector3::Zero();
        Quaternion localRotation = Quaternion::Identity();
        Vector3 localScale = Vector3::One();
        Matrix4x4_SIMD localMatrix = Matrix4x4_SIMD::Identity();   // Local TRSから作る行列。localDirtyの間は古い
        bool localDirty = false;    // Local TRSの変更後、localMatrixが未更新。その行を更新するスレッドだけが触る
        TransformState state = TransformState::Clean;

        SERIALIZE_FIELDS(
            ("position", &TransformProcess::GetLocalPosition, &TransformProcess::SetLocalPosition)
            ("rotation", &TransformProcess::GetLocalRotation, &TransformProcess::SetLocalRotation)
            ("scale", &TransformProcess::GetLocalScale, &TransformProcess::SetLocalScale)
        )
    };

    /// @brief 描画収集が連続して読む計算済みWorld行列
    struct TransformCache
    {
        Matrix4x4_SIMD worldMatrix = Matrix4x4_SIMD::Identity();   // Transform::stateがCleanの間だけ有効
    };

    /// @brief TransformCacheの更新世代。WorldBoundsなどの後続Cacheが変化の検出に使う
    /// @note 全Entityの必須Component。値を進めるのは3DのTransformProcessだけ
    struct TransformVersion
    {
        uint32_t value = 1;     // WorldBounds::transformVersionの初期値0と必ず不一致になり初回計算される
    };

    /// @brief Entityを所有しない親子関係。空の親Handleはrootを表す
    /// @note 関係の変更はFacadeのSetParentを通す
    struct TransformHierarchy
    {
        EntityHandle parent;
        std::vector<EntityHandle> children;     // 破棄予約済みの子もリンク解除まで残る
    };
}

#endif // _TRANSFORM_DATA_H_
