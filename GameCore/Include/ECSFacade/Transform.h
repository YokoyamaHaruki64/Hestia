/*=============================================================================

 File   : Transform.h
 Desc   : EntityHandleを通してEngine.dll内のTransformを操作するGame向けFacade

------------------------------------------------------------------------------

 Date   : 2026/11/05
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _GAME_CORE_TRANSFORM_H_
#define _GAME_CORE_TRANSFORM_H_

#include <cassert>

#include "Engine/Include/API/ECSProcess/TransformAPI.h"
// Matrix4x4 との変換に使う Matrix4x4_SIMD::Load／Store の inline 定義
#include "Utility/Include/Math/H_SIMDMath.h"

namespace HestiaGame
{
    class World;

    /// @brief Engine.dllの必須Transformへの非所有Facade
    /// @note 生成元ECSの寿命内で使用。Component移動をまたいで保持できる
    /// Getは有効な対象を前提とする。無効時はDebug assert、assert無効時はIdentity相当
    /// Setは失敗時にfalseを返し、正本と親子関係を変更しない。接続済みFacadeではEngineが失敗をログに残す
    class Transform
    {
    public:
        using API = Hestia::TransformAPI;

        /// @brief 親なしを表す空のFacadeを作る
        Transform() = default;

        /// @brief 生成済みかつ破棄未予約のEntityか確認する。ログやassertは行わない
        /// @return 有効: true / 不在・生成待ち・破棄予約済み・ECS未接続: false
        bool IsValid() const noexcept { return m_api != nullptr && m_api->IsValid(m_entity); }

        /// @brief Local位置を値で取得する
        Vector3 GetLocalPosition() const
        {
            return HasAPIForGet() ? m_api->GetLocalPosition(m_entity) : Vector3::Zero();
        }
        /// @brief Local Quaternionを値で取得する
        Quaternion GetLocalRotation() const
        {
            return HasAPIForGet() ? m_api->GetLocalRotation(m_entity) : Quaternion::Identity();
        }
        /// @brief Local拡縮を値で取得する
        Vector3 GetLocalScale() const
        {
            return HasAPIForGet() ? m_api->GetLocalScale(m_entity) : Vector3::One();
        }

        /// @brief Local位置を変更し、子孫のWorldをdirtyにする
        /// @param position 有限な位置
        /// @return 成功: true / 対象・入力が無効: false
        bool SetLocalPosition(const Vector3& position)
        {
            return m_api != nullptr && m_api->SetLocalPosition(m_entity, position);
        }
        /// @brief Local回転を正規化して変更する。ゼロQuaternionはIdentity
        /// @param rotation 有限なQuaternion
        /// @return 成功: true / 対象・入力が無効: false
        bool SetLocalRotation(const Quaternion& rotation)
        {
            return m_api != nullptr && m_api->SetLocalRotation(m_entity, rotation);
        }
        /// @brief Local拡縮を変更する。負値と0も受け付ける
        /// @param scale 有限な拡縮
        /// @return 成功: true / 対象・入力が無効: false
        bool SetLocalScale(const Vector3& scale)
        {
            return m_api != nullptr && m_api->SetLocalScale(m_entity, scale);
        }

        /// @brief 必要な行列を更新してWorld位置を値で取得する
        Vector3 GetWorldPosition() const
        {
            return HasAPIForGet() ? m_api->GetWorldPosition(m_entity) : Vector3::Zero();
        }
        /// @brief 親子Quaternionを合成したWorld回転を取得する
        Quaternion GetWorldRotation() const
        {
            return HasAPIForGet() ? m_api->GetWorldRotation(m_entity) : Quaternion::Identity();
        }

        /// @brief World 回転に基づく前方の単位ベクトルを返す
        Vector3 Forward() const
        {
            return HasAPIForGet() ? m_api->GetWorldForward(m_entity) : Vector3::Forward();
        }

        /// @brief World 回転に基づく上方向の単位ベクトルを返す
        Vector3 Up() const
        {
            return HasAPIForGet() ? m_api->GetWorldUp(m_entity) : Vector3::Up();
        }

        /// @brief World 回転に基づく右方向の単位ベクトルを返す
        Vector3 Right() const
        {
            return HasAPIForGet() ? m_api->GetWorldRight(m_entity) : Vector3::Right();
        }

        /// @brief 変換後の基底長を使う符号付き近似World拡縮を取得する
        Vector3 GetWorldScale() const
        {
            return HasAPIForGet() ? m_api->GetWorldScale(m_entity) : Vector3::One();
        }
        /// @brief dirtyなら親を先に更新してWorld行列を値で取得する
        /// @note テーブルの中はSIMD型で受け渡し、Scriptへは通常の型で返す。行列計算が多い場合はSIMD型へ1回だけ読み込む
        Matrix4x4 GetWorldMatrix() const
        {
            return HasAPIForGet() ? m_api->GetWorldMatrix(m_entity).Store() : Matrix4x4::Identity();
        }

        /// @brief World 位置から Local 位置を求めて全成分を設定する
        /// @param position 有限なWorld位置
        /// @return 成功: true / 対象・入力が無効、または逆算不能で位置を保持: false
        bool SetWorldPosition(const Vector3& position)
        {
            return m_api != nullptr && m_api->SetWorldPosition(m_entity, position);
        }
        /// @brief 親のQuaternionを除いてLocal回転を設定する
        /// @param rotation 有限なWorld回転
        /// @return 成功: true / 対象・入力が無効: false
        bool SetWorldRotation(const Quaternion& rotation)
        {
            return m_api != nullptr && m_api->SetWorldRotation(m_entity, rotation);
        }
        /// @brief World拡縮を逆算する。逆算不能なLocal成分は従来値を保持する
        /// @param scale 有限な符号付きWorld拡縮
        /// @return 成功: true / 対象・入力が無効: false
        bool SetWorldScale(const Vector3& scale)
        {
            return m_api != nullptr && m_api->SetWorldScale(m_entity, scale);
        }
        /// @brief World行列をTRSへ近似し、Local TRSへ変換して設定する
        /// @param matrix 有限な行ベクトル用アフィン行列。せん断の完全維持は保証しない
        /// @return 成功: true / 対象・入力が無効、または親の変換を逆算できない場合: false。Local TRSを保持する
        bool SetWorldMatrix(const Matrix4x4& matrix)
        {
            return m_api != nullptr && m_api->SetWorldMatrix(m_entity, Matrix4x4_SIMD::Load(matrix));
        }

        /// @brief World 軸または自身の回転軸に沿って移動する
        /// @param delta ワールド単位の移動量
        /// @param space 移動量の基準となる座標系
        /// @return 成功: true / 対象・入力が無効、または逆算不能で位置を保持: false
        bool Translate(const Vector3& delta, Hestia::Space space = Hestia::Space::World)
        {
            return m_api != nullptr && m_api->Translate(m_entity, delta, space);
        }

        /// @brief World 軸または自身の回転軸を基準に差分回転を適用する
        /// @param delta 適用する差分回転
        /// @param space 差分回転の基準となる座標系
        /// @return 成功: true / 対象・入力・更新結果が無効: false
        bool Rotate(const Quaternion& delta, Hestia::Space space = Hestia::Space::World)
        {
            return m_api != nullptr && m_api->Rotate(m_entity, delta, space);
        }

        /// @brief 現在の Local 拡縮に成分ごとに倍率を掛ける
        /// @param factor 各軸に掛ける倍率
        /// @return 成功: true / 対象・入力・更新結果が無効: false
        bool Scale(const Vector3& factor)
        {
            return m_api != nullptr && m_api->Scale(m_entity, factor);
        }

        /// @brief 親のFacadeを値で取得する。rootなら空のFacade
        Transform GetParent() const
        {
            return HasAPIForGet() ? Transform(m_api->GetParent(m_entity), m_api) : Transform{};
        }

        /// @brief 生存中の直属の子を階層順で取得する。未接続・無効な親の場合は空
        std::vector<Hestia::EntityHandle> GetChildren() const
        {
            return m_api != nullptr && m_api->GetChildren != nullptr ? m_api->GetChildren(m_entity) :
                std::vector<Hestia::EntityHandle>{};
        }

        /// @brief 親を変更する。KeepWorld は World 位置、回転、近似拡縮を維持する
        /// @param parent 新しい親。空のFacadeなら親解除
        /// @param mode KeepWorldまたはKeepLocal
        /// @return 成功: true / 無効な対象・親・mode、循環、KeepWorld の逆算不能: false
        bool SetParent(const Transform& parent, Hestia::ParentMode mode = Hestia::ParentMode::KeepWorld)
        {
            return m_api != nullptr && m_api->SetParent(m_entity, parent.m_entity, mode);
        }

        /// @brief Static を切り替える。ON は祖先も、OFF は子孫も合わせて切り替える
        /// @param isStatic true: ワールド変換が変わらない Entity として扱う
        /// @return 成功: true / 無効な対象、構造変更中: false
        bool SetStatic(bool isStatic)
        {
            return m_api != nullptr && m_api->SetStatic != nullptr && m_api->SetStatic(m_entity, isStatic);
        }

    private:
        friend class World;

        // World::GetProcess や GetParent が対象 Entity と接続中の API から生成する
        Transform(Hestia::EntityHandle entity, const API* api) noexcept
            : m_entity(entity), m_api(api)
        {
        }

        // Get 系の前提として API の接続を確認する。未接続は Debug で assert
        bool HasAPIForGet() const noexcept
        {
            assert(m_api != nullptr && "Transform Get requires a live Entity");
            return m_api != nullptr;
        }

        Hestia::EntityHandle m_entity;
        const API* m_api = nullptr;     // Engine が所有する Process API の借用。未接続なら null
    };
}

#endif // _GAME_CORE_TRANSFORM_H_
