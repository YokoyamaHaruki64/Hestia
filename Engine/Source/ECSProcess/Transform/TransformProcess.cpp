/*=============================================================================

 File   : TransformProcess.cpp
 Desc   : Transformの階層更新とWorld変換を実装する

------------------------------------------------------------------------------

 Date   : 2026/11/05
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include <unordered_set>
#include "ECSProcess/Transform/TransformProcess.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <limits>

#include "ECS/ECSSystem.h"
#include "Log/Logger.h"
#include "ECSProcess/Transform/EntityHierarchy.h"

namespace Hestia
{
    namespace
    {
        // 行ベクトル形式の行列から指定行の基底ベクトルを取り出す
        Vector3 Basis(const Matrix4x4_SIMD& matrix, size_t row)
        {
            return { matrix[row][0], matrix[row][1], matrix[row][2] };
        }

        // Quaternionを回転行列へ変換する
        Matrix4x4_SIMD RotationMatrix(const Quaternion& rotation)
        {
            return Quaternion_SIMD::Load(rotation).ToMatrix();
        }

        // 全成分が有限値か
        bool IsFinite(const Vector3& value)
        {
            return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
        }

        // 全成分が有限値か
        bool IsFinite(const Quaternion& value)
        {
            return std::isfinite(value.x) && std::isfinite(value.y) &&
                std::isfinite(value.z) && std::isfinite(value.w);
        }

        // 各基底の長さを、基準回転と逆向きなら負にして返す
        Vector3 SignedLengths(const Matrix4x4_SIMD& matrix, const Matrix4x4_SIMD& rotation)
        {
            // 基底の長さを拡縮とし、基準回転との内積から符号を決める
            float values[3];
            for (size_t row = 0; row < 3; ++row)
            {
                const Vector3 basis = Basis(matrix, row);
                values[row] = basis.Length() *
                    (Vector3::Dot(basis, Basis(rotation, row)) < 0.0f ? -1.0f : 1.0f);
            }
            return { values[0], values[1], values[2] };
        }

        // Local TRSが変わっていればLocal行列を作り直す。親だけが変わった場合は再利用する
        void RefreshLocalMatrix(Transform& transform)
        {
            if (!transform.localDirty)
                return;

            Matrix4x4_SIMD::ComposeSRT(transform.localScale, RotationMatrix(transform.localRotation),
                transform.localPosition, transform.localMatrix);
            transform.localDirty = false;
        }

        // Localを最新にし、親のWorldと合成して直接書き込む。親がなければLocalがそのままWorldになる
        void ComposeWorldMatrix(Transform& transform, const Matrix4x4_SIMD* parentWorld, Matrix4x4_SIMD& result)
        {
            RefreshLocalMatrix(transform);
            if (parentWorld != nullptr)
                Matrix4x4_SIMD::Multiply(transform.localMatrix, *parentWorld, result);
            else
                result = transform.localMatrix;
        }

        // Runの並列の更新中だけ、状態を原子的に読み書きする。Chunkの移動やコピーには影響しない
        using StateRef = std::atomic_ref<TransformState>;
        static_assert(StateRef::is_always_lock_free);
    }

    bool TransformProcess::Resolve(EntityHandle handle) noexcept
    {
        // 操作のたびにHandleを引き直し、破棄予約済みのEntityを除く
        return ECSSystem::IsLive(handle);
    }

    bool TransformProcess::SetParent(EntityHandle entity, EntityHandle parent, ParentMode mode)
    {
        // 3D TransformとCacheが揃ったEntityだけを受け付ける
        const bool live = Resolve(entity);
        if (!live || ECSSystem::GetComponent<Transform>(entity) == nullptr ||
            ECSSystem::GetComponent<TransformCache>(entity) == nullptr ||
            ECSSystem::GetComponent<TransformHierarchy>(entity) == nullptr)
        {
            Logger::Error("Transform SetParent requires a live 3D Entity");
            return false;
        }
        if ((mode != ParentMode::KeepWorld && mode != ParentMode::KeepLocal) ||
            (parent.IsValid() && (!Resolve(parent) ||
                ECSSystem::GetComponent<Transform>(parent) == nullptr ||
                ECSSystem::GetComponent<TransformCache>(parent) == nullptr ||
                ECSSystem::GetComponent<TransformHierarchy>(parent) == nullptr)) ||
            (!parent.IsValid() && parent != EntityHandle{}))
        {
            Logger::Error("Transform received an invalid 3D parent or ParentMode");
            return false;
        }

        // KeepWorld計算より先に循環を検証し、リンク先の容量も確保する
        if (!EntityHierarchy::PrepareParentChange(entity, parent))
        {
            Logger::Error("Transform parent would form an invalid hierarchy");
            return false;
        }

        auto& hierarchy = *ECSSystem::GetComponent<TransformHierarchy>(entity);
        if (hierarchy.parent == parent)
            return true;

        // KeepWorldは旧階層のWorldで逆算し、Static切替に失敗した場合に戻せるようLocalを記録する
        auto& transform = *ECSSystem::GetComponent<Transform>(entity);
        Transform previous;
        if (mode == ParentMode::KeepWorld)
        {
            const auto& oldWorld = EnsureWorld(entity);
            previous = transform;
            const Vector3 position{ oldWorld[3][0], oldWorld[3][1], oldWorld[3][2] };
            const Row row{ &transform, &hierarchy, ECSSystem::HasComponent<StaticTag>(entity) };
            if (!WriteWorld(entity, row, parent, position, WorldRotation(entity), WorldScale(entity)))
                return false;
        }

        // StaticTagの移行で列が移動するため、リンク確定後はHandleから引き直す
        if (!EntityHierarchy::CommitParentChange(entity, parent))
        {
            if (mode == ParentMode::KeepWorld)
                *ECSSystem::GetComponent<Transform>(entity) = previous;
            return false;
        }
        MarkWorldDirty(*ECSSystem::GetComponent<Transform>(entity),
            *ECSSystem::GetComponent<TransformHierarchy>(entity));

        // 新しい親の下でStaticのままなら、Runを待たずにその場で確定する
        SettleStatic(entity);
        return true;
    }

    void TransformProcess::MarkWorldDirty(Transform& transform,
        const TransformHierarchy& hierarchy)
    {
        // dirtyな枝は伝播済みで、再計算も親が先なので再通知は不要
        if (transform.state != TransformState::Clean)
            return;

        // 自身のCacheを無効化し、生存中の子へ通知を伝える
        transform.state = TransformState::Dirty;
        for (EntityHandle child : hierarchy.children)
        {
            if (!ECSSystem::IsLive(child))
                continue;

            // UIの子は共通リンクだけを共有し、座標DirtyはUI側が処理する
            auto* childTransform = ECSSystem::GetComponent<Transform>(child);
            auto* childHierarchy = ECSSystem::GetComponent<TransformHierarchy>(child);
            if (childTransform != nullptr && childHierarchy != nullptr)
                MarkWorldDirty(*childTransform, *childHierarchy);
        }
    }

    void TransformProcess::UpdateWorld(EntityHandle handle, Transform& transform,
        TransformCache& cache, TransformVersion& version, const TransformHierarchy& hierarchy)
    {
        // Cacheが有効なら、親を検索せずに済む
        if (transform.state == TransformState::Clean)
            return;

        // Chunkの走査順に関係なく、合成に使う親のWorldを先に確定する
        const Matrix4x4_SIMD* parentWorld = nullptr;
        if (hierarchy.parent.IsValid())
            parentWorld = &EnsureWorld(hierarchy.parent);

        // Localを親のWorldと合成し、書き込みが済んでからCacheを有効にする
        ComposeWorldMatrix(transform, parentWorld, cache.worldMatrix);
        transform.state = TransformState::Clean;

        // 後続Cacheは世代の不一致だけで変化を知る。Transform側からは後続の型を参照しない
        ++version.value;

        // 遅延取得と PreRender のどちらで確定しても同じ差分を通知する
        ECSSystem::NotifyStaticEntityChanged(handle);
    }

    const Matrix4x4_SIMD& TransformProcess::EnsureWorld(EntityHandle handle)
    {
        auto* transform = ECSSystem::GetComponent<Transform>(handle);
        if (transform == nullptr)
        {
            // 3DとUIの境界では親の座標系を合成しない
            static const auto identity = Matrix4x4_SIMD::Identity();
            return identity;
        }

        // 現在の列をHandleから解決し、PreRenderと同じ更新経路に渡す
        auto& cache = *ECSSystem::GetComponent<TransformCache>(handle);
        UpdateWorld(handle, *transform, cache, *ECSSystem::GetComponent<TransformVersion>(handle),
            *ECSSystem::GetComponent<TransformHierarchy>(handle));
        return cache.worldMatrix;
    }

    void TransformProcess::Run(size_t count, const Entity* entities, Write<Transform> transforms,
        Write<TransformCache> caches, Write<TransformVersion> versions, Read<TransformHierarchy> hierarchies,
        Without<StaticTag>)
    {
        // activeにかかわらず列を走査し、破棄予約済みの行だけを除く
        for (size_t index = 0; index < count; ++index)
        {
            if (entities[index].IsDestroy())
                continue;

            // ふだん大半を占めるCleanの行は、自分の列を読むだけで飛ばし、親を引かない
            auto& transform = transforms[index];
            const StateRef state(transform.state);
            if (state.load(std::memory_order_relaxed) != TransformState::Dirty)
                continue;

            // 親がCleanでなければ、親の側の起点が下る更新で処理するので飛ばす
            // Staticの親は変更時に確定済みなので常にCleanで、その下のDynamicの子はここで起点になる
            const auto& hierarchy = hierarchies[index];
            const Matrix4x4_SIMD* parentWorld = nullptr;
            if (hierarchy.parent.IsValid())
            {
                // 3DとUIの境界では親の座標系を合成しない
                auto* parent = ECSSystem::GetComponent<Transform>(hierarchy.parent);
                if (parent != nullptr)
                {
                    if (StateRef(parent->state).load(std::memory_order_acquire) != TransformState::Clean)
                        continue;
                    parentWorld = &ECSSystem::GetComponent<TransformCache>(hierarchy.parent)->worldMatrix;
                }
            }

            // 親を確かめる間に、祖先の起点が自分のサブツリーを処理し終えていることがある。読み直して二重に更新しない
            if (state.load(std::memory_order_acquire) != TransformState::Dirty)
                continue;
            UpdateSubtree(transform, caches[index], versions[index], hierarchy, parentWorld);
        }
    }

    void TransformProcess::UpdateSubtree(Transform& transform, TransformCache& cache, TransformVersion& version,
        const TransformHierarchy& hierarchy, const Matrix4x4_SIMD* parentWorld)
    {
        // 更新中の印を立てる。この行や子孫に来た他のジョブは、自分か親がCleanでないので飛ばす
        const StateRef state(transform.state);
        state.store(TransformState::Updating, std::memory_order_relaxed);

        // Localを親のWorldと合成し、後続Cacheへは世代の不一致で変化を伝える
        ComposeWorldMatrix(transform, parentWorld, cache.worldMatrix);
        ++version.value;

        // Dirtyは子孫まで伝播済みなので、生存中の3Dの子はすべて未更新。他のChunkの行でもここで書く
        // Dynamicの行の子はすべてDynamicで、Staticの変更通知は要らない
        for (const EntityHandle child : hierarchy.children)
        {
            if (!ECSSystem::IsLive(child))
                continue;

            auto* childTransform = ECSSystem::GetComponent<Transform>(child);
            if (childTransform == nullptr)
                continue;
            UpdateSubtree(*childTransform, *ECSSystem::GetComponent<TransformCache>(child),
                *ECSSystem::GetComponent<TransformVersion>(child),
                *ECSSystem::GetComponent<TransformHierarchy>(child), &cache.worldMatrix);
        }

        // 子孫の書き込みを終えてから公開する。子→親の順にCleanになるので、親のCleanを見たジョブには子孫の更新も見える
        state.store(TransformState::Clean, std::memory_order_release);
    }

    void TransformProcess::SettleStatic(EntityHandle entity)
    {
        // Dynamicの行は次のRunで更新するので、ここでは確定しない。破棄予約済みの行も除く
        const auto* slot = ECSSystem::GetLiveEntitySlot(entity);
        if (slot == nullptr || !ECSSystem::IsStatic(*slot) || ECSSystem::GetComponent<Transform>(*slot) == nullptr)
            return;

        // Staticの親はStaticか親なしで確定済みなので、遅延取得と同じ経路で自分を確定して通知する
        const auto& hierarchy = *ECSSystem::GetComponent<TransformHierarchy>(*slot);
        EnsureWorld(entity);

        // 遅延取得は子孫をDirtyのまま残すので、Staticの子孫へ下る。Dynamicの子は次のRunに任せる
        for (const EntityHandle child : hierarchy.children)
            SettleStatic(child);
    }

    bool TransformProcess::WriteLocal(EntityHandle entity, const Row& row, const Vector3& position,
        const Quaternion& rotation, const Vector3& scale)
    {
        // 途中まで書き換わらないよう、TRS一式を先に検証する
        if (!IsFinite(position) || !IsFinite(rotation) || !IsFinite(scale))
        {
            Logger::Error("Transform received a non-finite TRS");
            return false;
        }

        // 回転を正規化してLocalの正本を確定する
        auto& transform = *row.transform;
        transform.localPosition = position;
        transform.localRotation = rotation.Normalized();
        transform.localScale = scale;

        // 行列の再計算は遅延させ、子孫のWorldまで無効化する
        transform.localDirty = true;
        MarkWorldDirty(transform, *row.hierarchy);

        // Staticの行はRunで走査しないため、変更したその場で子孫まで確定する。Dynamicは判定済みなので引き直さない
        if (row.isStatic)
            SettleStatic(entity);
        return true;
    }

    bool TransformProcess::SetLocalTRS(EntityHandle entity, Transform& transform, const TransformHierarchy& hierarchy,
        const Vector3& position, const Quaternion& rotation, const Vector3& scale)
    {
        // 借用済みの列を使う経路はまれなので、Staticかどうかだけを引く
        const Row row{ &transform, &hierarchy, ECSSystem::HasComponent<StaticTag>(entity) };
        return WriteLocal(entity, row, position, rotation, scale);
    }

    Quaternion TransformProcess::WorldRotation(EntityHandle handle)
    {
        // 拡縮の影響を受けないよう、Local回転を子から親の順に合成する
        Quaternion rotation = Quaternion::Identity();
        while (handle.IsValid())
        {
            const auto* transform = ECSSystem::GetComponent<Transform>(handle);
            if (transform == nullptr)
                break;
            rotation = (rotation * transform->localRotation).Normalized();
            handle = ECSSystem::GetComponent<TransformHierarchy>(handle)->parent;
        }
        return rotation;
    }

    Vector3 TransformProcess::ScaleFactors(EntityHandle parent,
        const Quaternion& localRotation, const Quaternion& worldRotation)
    {
        // Local拡縮を掛ける前の基底に親の変換を適用し、各軸の倍率を求める
        Matrix4x4_SIMD basis = RotationMatrix(localRotation);
        if (parent.IsValid())
            basis *= EnsureWorld(parent);
        return SignedLengths(basis, RotationMatrix(worldRotation));
    }

    Vector3 TransformProcess::WorldScale(EntityHandle handle)
    {
        // 親の変換が各軸へ与える倍率をLocal拡縮に掛ける
        const auto& transform = *ECSSystem::GetComponent<Transform>(handle);
        const Vector3 factors = ScaleFactors(
            ECSSystem::GetComponent<TransformHierarchy>(handle)->parent,
            transform.localRotation, WorldRotation(handle));
        return { transform.localScale.x * factors.x,
            transform.localScale.y * factors.y, transform.localScale.z * factors.z };
    }

    bool TransformProcess::TryLocalPosition(const Matrix4x4_SIMD& parentWorld,
        const Vector3& worldPosition, Vector3& localPosition)
    {
        // 桁落ちを抑えるため、逆算はdoubleの行ベクトルで行う
        using Row = std::array<double, 3>;
        const auto readRow = [&parentWorld](size_t index)
        {
            const auto row = parentWorld[index];
            return Row{ row[0], row[1], row[2] };
        };
        const auto cross = [](const Row& a, const Row& b)
        {
            return Row{ a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2],
                a[0] * b[1] - a[1] * b[0] };
        };
        const auto dot = [](const Row& a, const Row& b)
        {
            return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
        };

        // 親の線形部の余因子から行ベクトル用の逆変換を作る
        const Row x = readRow(0);
        const Row y = readRow(1);
        const Row z = readRow(2);
        const Row inverseX = cross(y, z);
        const Row inverseY = cross(z, x);
        const Row inverseZ = cross(x, y);
        const double determinant = dot(x, inverseX);

        // 行列が一様に小さい場合と、ゼロ拡縮などで逆算が不安定な場合を区別する
        constexpr double RELATIVE_INVERSE_TOLERANCE_SQUARED = 1.0e-12;
        const double matrixNormSqr = dot(x, x) + dot(y, y) + dot(z, z);
        const double adjugateNormSqr = dot(inverseX, inverseX) + dot(inverseY, inverseY) + dot(inverseZ, inverseZ);
        if (!(determinant * determinant >
            RELATIVE_INVERSE_TOLERANCE_SQUARED * matrixNormSqr * adjugateNormSqr))
            return false;

        // 平行移動を除いてから逆変換し、全成分が格納可能な場合だけ結果を返す
        const Row translation = readRow(3);
        const Row offset{ worldPosition.x - translation[0], worldPosition.y - translation[1],
            worldPosition.z - translation[2] };
        const double inverseDeterminant = 1.0 / determinant;
        const Row local{ dot(offset, inverseX) * inverseDeterminant, dot(offset, inverseY) * inverseDeterminant,
            dot(offset, inverseZ) * inverseDeterminant };
        constexpr double MAX_LOCAL = std::numeric_limits<float>::max();
        if (!(std::abs(local[0]) <= MAX_LOCAL && std::abs(local[1]) <= MAX_LOCAL && std::abs(local[2]) <= MAX_LOCAL))
            return false;

        localPosition = { static_cast<float>(local[0]), static_cast<float>(local[1]), static_cast<float>(local[2]) };
        return true;
    }

    bool TransformProcess::WriteWorld(EntityHandle entity, const Row& row, EntityHandle parent,
        const Vector3& position, const Quaternion& rotation, const Vector3& scale)
    {
        const auto warnAndFail = []
        {
            Logger::Warning("Transform could not convert World TRS to finite Local TRS");
            return false;
        };

        // 入力を検証し、親なしならWorldをそのままLocalとして書き込む
        if (!IsFinite(position) || !IsFinite(rotation) || !IsFinite(scale))
            return warnAndFail();

        if (!parent.IsValid())
            return WriteLocal(entity, row, position, rotation, scale);

        // 親の変換を逆算できない場合は、どのLocal成分も変更しない
        Vector3 localPosition;
        if (!TryLocalPosition(EnsureWorld(parent), position, localPosition))
            return warnAndFail();

        // 親の回転を除いた基底から、Localの各軸にかかる倍率を求める
        const Quaternion worldRotation = rotation.Normalized();
        const Quaternion parentRotation = WorldRotation(parent);
        const Quaternion localRotation = (worldRotation * parentRotation.Inversed()).Normalized();
        const Vector3 factors = ScaleFactors(parent, localRotation, worldRotation);
        if (!IsFinite(factors) || factors.x == 0.0f || factors.y == 0.0f || factors.z == 0.0f)
            return warnAndFail();

        // 除算結果まで有限な場合だけLocalへ書き込む
        const Vector3 localScale = scale / factors;
        if (!IsFinite(localRotation) || !IsFinite(localScale))
            return warnAndFail();

        return WriteLocal(entity, row, localPosition, localRotation, localScale);
    }

    bool TransformProcess::DecomposeWorld(const Matrix4x4_SIMD& matrix,
        const Quaternion& fallback, Vector3& position, Quaternion& rotation, Vector3& scale)
    {
        // 非有限値や射影成分を含む行列はTRSへの近似対象から外す
        for (size_t index = 0; index < 16; ++index)
            if (!std::isfinite(matrix.At(index)))
                return false;

        constexpr float AFFINE_TOLERANCE = 1.0e-6f;
        if (std::abs(matrix[0][3]) > AFFINE_TOLERANCE ||
            std::abs(matrix[1][3]) > AFFINE_TOLERANCE ||
            std::abs(matrix[2][3]) > AFFINE_TOLERANCE ||
            std::abs(matrix[3][3] - 1.0f) > AFFINE_TOLERANCE)
            return false;

        // X基底を回転の基準にし、軸が潰れていれば現在の回転から補う
        const Matrix4x4_SIMD previous = RotationMatrix(fallback);
        Vector3 x = Basis(matrix, 0);
        if (x.LengthSqr() == 0.0f)
            x = Basis(previous, 0);
        x = x.Normalized();

        // Xへの射影を除いてYを直交化し、せん断を回転へ持ち込まない
        Vector3 y = Basis(matrix, 1);
        y -= x * Vector3::Dot(x, y);
        if (y.LengthSqr() < AFFINE_TOLERANCE * AFFINE_TOLERANCE)
        {
            y = Basis(previous, 1);
            y -= x * Vector3::Dot(x, y);
        }
        if (y.LengthSqr() < AFFINE_TOLERANCE * AFFINE_TOLERANCE)
        {
            // 現在の回転からもYが得られなければ、Xと平行になりにくい軸を使う
            y = std::abs(x.y) < 0.9f ? Vector3::Up() : Vector3::Right();
            y -= x * Vector3::Dot(x, y);
        }

        // 外積で回転基底を確定し、元の基底との比較から拡縮の符号を求める
        y = y.Normalized();
        const Vector3 z = Vector3::Cross(x, y).Normalized();
        y = Vector3::Cross(z, x);
        const Matrix4x4_SIMD orthogonal(
            x.x, x.y, x.z, 0.0f, y.x, y.y, y.z, 0.0f,
            z.x, z.y, z.z, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f);
        rotation = Quaternion_SIMD::FromRotationMatrix(orthogonal).Store().Normalized();
        position = Basis(matrix, 3);
        scale = SignedLengths(matrix, orthogonal);
        return true;
    }
    bool TransformProcess::IsValid(EntityHandle entity) noexcept
    {
        return Resolve(entity);
    }

    bool TransformProcess::ResolveForGet(EntityHandle entity)
    {
        const bool live = Resolve(entity);
        if (!live)
        {
            // Debugで停止する前に理由を記録し、assert無効時はGetterの既定値に委ねる
            Logger::Error("Transform Get requires a live Entity");
            assert(live && "Transform Get requires a live Entity");
        }
        return live;
    }

    std::optional<TransformProcess::Row> TransformProcess::ResolveForSet(EntityHandle entity)
    {
        // Handleは1回だけ引き、同じ行から列とStaticかどうかを読む。Scriptが毎フレーム大量に呼ぶため
        const auto* slot = ECSSystem::GetLiveEntitySlot(entity);
        auto* transform = slot != nullptr ? ECSSystem::GetComponent<Transform>(*slot) : nullptr;
        const auto* hierarchy = slot != nullptr ? ECSSystem::GetComponent<const TransformHierarchy>(*slot) : nullptr;
        if (transform == nullptr || hierarchy == nullptr)
        {
            Logger::Error("Transform Set requires a live Entity");
            return std::nullopt;
        }
        return Row{ transform, hierarchy, ECSSystem::IsStatic(*slot) };
    }

    Vector3 TransformProcess::GetLocalPosition(EntityHandle entity)
    {
        const bool live = ResolveForGet(entity);
        return live ? ECSSystem::GetComponent<Transform>(entity)->localPosition :
            Vector3::Zero();
    }

    Quaternion TransformProcess::GetLocalRotation(EntityHandle entity)
    {
        const bool live = ResolveForGet(entity);
        return live ? ECSSystem::GetComponent<Transform>(entity)->localRotation :
            Quaternion::Identity();
    }

    Vector3 TransformProcess::GetLocalScale(EntityHandle entity)
    {
        const bool live = ResolveForGet(entity);
        return live ? ECSSystem::GetComponent<Transform>(entity)->localScale :
            Vector3::One();
    }

    bool TransformProcess::SetLocalPosition(EntityHandle entity, const Vector3& position)
    {
        const auto row = ResolveForSet(entity);
        if (!row)
            return false;

        const auto& transform = *row->transform;
        return WriteLocal(entity, *row, position, transform.localRotation, transform.localScale);
    }

    bool TransformProcess::SetLocalRotation(EntityHandle entity, const Quaternion& rotation)
    {
        const auto row = ResolveForSet(entity);
        if (!row)
            return false;

        const auto& transform = *row->transform;
        return WriteLocal(entity, *row, transform.localPosition, rotation, transform.localScale);
    }

    bool TransformProcess::SetLocalScale(EntityHandle entity, const Vector3& scale)
    {
        const auto row = ResolveForSet(entity);
        if (!row)
            return false;

        const auto& transform = *row->transform;
        return WriteLocal(entity, *row, transform.localPosition, transform.localRotation, scale);
    }

    Matrix4x4_SIMD TransformProcess::GetWorldMatrix(EntityHandle entity)
    {
        const bool live = ResolveForGet(entity);
        return live ? TransformProcess::EnsureWorld(entity) :
            Matrix4x4_SIMD::Identity();
    }

    Vector3 TransformProcess::GetWorldPosition(EntityHandle entity)
    {
        const Matrix4x4_SIMD matrix = GetWorldMatrix(entity);
        return { matrix[3][0], matrix[3][1], matrix[3][2] };
    }

    Quaternion TransformProcess::GetWorldRotation(EntityHandle entity)
    {
        const bool live = ResolveForGet(entity);
        if (!live)
            return Quaternion::Identity();

        // 行列Cacheを更新し、回転は拡縮の影響を受けないQuaternionの合成値から取る
        TransformProcess::EnsureWorld(entity);
        return TransformProcess::WorldRotation(entity);
    }

    Vector3 TransformProcess::GetWorldForward(EntityHandle entity)
    {
        return GetWorldRotation(entity).Forward();
    }

    Vector3 TransformProcess::GetWorldUp(EntityHandle entity)
    {
        return GetWorldRotation(entity).Up();
    }

    Vector3 TransformProcess::GetWorldRight(EntityHandle entity)
    {
        return GetWorldRotation(entity).Right();
    }

    Vector3 TransformProcess::GetWorldScale(EntityHandle entity)
    {
        const bool live = ResolveForGet(entity);
        if (!live)
            return Vector3::One();

        // 行列Cacheを更新し、親の変換を反映した基底から拡縮を求める
        TransformProcess::EnsureWorld(entity);
        return TransformProcess::WorldScale(entity);
    }

    bool TransformProcess::SetWorldPosition(EntityHandle entity, const Vector3& position)
    {
        // 有効な対象と有限な入力だけを座標変換へ渡す
        const auto row = ResolveForSet(entity);
        if (!row)
            return false;

        if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z))
        {
            Logger::Error("Transform received a non-finite World position");
            return false;
        }

        // 親なしなら World と Local は同じ。親があれば座標全体を逆算する
        const auto& transform = *row->transform;
        const auto& hierarchy = *row->hierarchy;
        Vector3 local = position;
        if (hierarchy.parent.IsValid() &&
            !TransformProcess::TryLocalPosition(TransformProcess::EnsureWorld(hierarchy.parent), position, local))
        {
            // 部分更新すると指定位置とは異なる場所に移動するため、書き込み前に戻る
            Logger::Warning("Transform SetWorldPosition could not solve a finite Local position from the parent");
            return false;
        }

        return WriteLocal(entity, *row, local, transform.localRotation, transform.localScale);
    }

    bool TransformProcess::SetWorldRotation(EntityHandle entity, const Quaternion& rotation)
    {
        // 対象と入力を検証してから、Quaternionを正規化する
        const auto row = ResolveForSet(entity);
        if (!row)
            return false;

        if (!std::isfinite(rotation.x) || !std::isfinite(rotation.y) ||
            !std::isfinite(rotation.z) || !std::isfinite(rotation.w))
        {
            Logger::Error("Transform received a non-finite World rotation");
            return false;
        }

        // 親の回転を取り除き、Localの位置と拡縮を保持する
        const auto& transform = *row->transform;
        const auto& hierarchy = *row->hierarchy;
        const Quaternion parent = hierarchy.parent.IsValid() ?
            TransformProcess::WorldRotation(hierarchy.parent) : Quaternion::Identity();
        return WriteLocal(entity, *row, transform.localPosition,
            rotation.Normalized() * parent.Inversed(), transform.localScale);
    }

    bool TransformProcess::SetWorldScale(EntityHandle entity, const Vector3& scale)
    {
        // 非有限値がLocalへ伝わらないよう、変換前に入力を検証する
        const auto row = ResolveForSet(entity);
        if (!row)
            return false;

        if (!std::isfinite(scale.x) || !std::isfinite(scale.y) || !std::isfinite(scale.z))
        {
            Logger::Error("Transform received a non-finite World scale");
            return false;
        }

        // 現在の回転を基準に、親の変換が各軸に与える倍率を求める
        const auto& transform = *row->transform;
        const Vector3 factors = TransformProcess::ScaleFactors(row->hierarchy->parent,
            transform.localRotation, TransformProcess::WorldRotation(entity));

        // 親の拡縮が戻ったときに使えるよう、逆算できない軸のLocal値を残す
        const Vector3 local = {
            factors.x == 0.0f ? transform.localScale.x : scale.x / factors.x,
            factors.y == 0.0f ? transform.localScale.y : scale.y / factors.y,
            factors.z == 0.0f ? transform.localScale.z : scale.z / factors.z };
        return WriteLocal(entity, *row, transform.localPosition, transform.localRotation, local);
    }

    bool TransformProcess::SetWorldMatrix(EntityHandle entity, const Matrix4x4_SIMD& matrix)
    {
        const auto row = ResolveForSet(entity);
        if (!row)
            return false;

        // 入力をWorld TRSへ近似し、座標変換に使えない行列は書き込み前に拒否する
        Vector3 position;
        Quaternion rotation;
        Vector3 scale;
        if (!TransformProcess::DecomposeWorld(matrix, TransformProcess::WorldRotation(entity),
            position, rotation, scale))
        {
            Logger::Error("Transform requires a finite affine World matrix");
            return false;
        }

        // 現在の親を基準にLocalへ変換して、TRSの正本を確定する
        return WriteWorld(entity, *row, row->hierarchy->parent, position, rotation, scale);
    }

    bool TransformProcess::Translate(EntityHandle entity, const Vector3& delta, Space space)
    {
        if (!ResolveForSet(entity))
            return false;

        if ((space != Space::World && space != Space::Self) ||
            !std::isfinite(delta.x) || !std::isfinite(delta.y) || !std::isfinite(delta.z))
        {
            Logger::Error("Transform Translate requires a finite delta and a valid Space");
            return false;
        }

        // Self の移動量は World 回転だけを使って向きを変える
        const Vector3 worldDelta = space == Space::Self ?
            TransformProcess::WorldRotation(entity).RotateVector(delta) : delta;

        // 移動先を World 位置として渡し、SetWorldPosition で Local へ書き戻す
        const auto& matrix = TransformProcess::EnsureWorld(entity);
        const Vector3 position = { matrix[3][0], matrix[3][1], matrix[3][2] };
        return SetWorldPosition(entity, position + worldDelta);
    }

    bool TransformProcess::Rotate(EntityHandle entity, const Quaternion& delta, Space space)
    {
        const auto row = ResolveForSet(entity);
        if (!row)
            return false;

        if ((space != Space::World && space != Space::Self) ||
            !std::isfinite(delta.x) || !std::isfinite(delta.y) ||
            !std::isfinite(delta.z) || !std::isfinite(delta.w))
        {
            Logger::Error("Transform Rotate requires a finite delta and a valid Space");
            return false;
        }

        const auto& transform = *row->transform;
        const auto& hierarchy = *row->hierarchy;
        Quaternion localDelta = delta.Normalized();

        // World の差分を親の座標系へ移し、Local 回転の後に適用する
        if (space == Space::World && hierarchy.parent.IsValid())
        {
            const Quaternion parent = TransformProcess::WorldRotation(hierarchy.parent);
            localDelta = parent * localDelta * parent.Inversed();
        }

        // Self の差分は、元の Local 回転より先に適用して自身の軸を使う
        const Quaternion rotation = space == Space::Self ?
            localDelta * transform.localRotation : transform.localRotation * localDelta;
        return WriteLocal(entity, *row, transform.localPosition, rotation, transform.localScale);
    }

    bool TransformProcess::Scale(EntityHandle entity, const Vector3& factor)
    {
        const auto row = ResolveForSet(entity);
        if (!row)
            return false;

        // 成分ごとに倍率を掛け、既存の TRS 書き込みで結果を検証する
        const auto& transform = *row->transform;
        const Vector3 scale = transform.localScale * factor;
        return WriteLocal(entity, *row, transform.localPosition, transform.localRotation, scale);
    }

    std::vector<EntityHandle> TransformProcess::GetChildren(EntityHandle entity)
    {
        // 破棄予約からリンク解除までは子一覧に残るため、生存中の子だけを返す
        const auto children = EntityHierarchy::GetChildren(entity);
        std::vector<EntityHandle> result;
        result.reserve(children.size());
        for (const auto child : children)
        {
            if (Resolve(child))
                result.push_back(child);
        }
        return result;
    }

    std::vector<EntityHandle> TransformProcess::CollectStaticChanges(EntityHandle entity, bool isStatic)
    {
        // 対象と子孫を集め、ONなら祖先も対象に含める
        auto entities = EntityHierarchy::GetAllHierarchy(entity);
        if (isStatic)
        {
            for (auto parent = EntityHierarchy::GetParent(entity); parent.IsValid();
                parent = EntityHierarchy::GetParent(parent))
                entities.push_back(parent);
        }

        std::erase_if(entities, [&](EntityHandle target) { return ECSSystem::HasComponent<StaticTag>(target) == isStatic; });
        return entities;
    }

    bool TransformProcess::ApplyStaticChanges(std::span<const EntityHandle> entities, bool isStatic)
    {
        // 構造変更中は付け外しが予約になり、不変条件が一時的に崩れるため受け付けない
        if (ECSSystem::IsStructureLocked())
            return false;
        if (entities.empty())
            return true;

        // 履歴の適用時も、記録外の親子に波及せず不変条件を保てるか先に検証する
        const std::unordered_set<EntityHandle, EntityHandleHash> changed(entities.begin(), entities.end());
        for (const auto entity : entities)
        {
            const auto* hierarchy = Resolve(entity) ? ECSSystem::GetComponent<const TransformHierarchy>(entity) : nullptr;
            if (hierarchy == nullptr || ECSSystem::HasComponent<StaticTag>(entity) == isStatic)
                return false;

            if (isStatic)
            {
                const auto parent = hierarchy->parent;
                if (parent.IsValid() && !changed.contains(parent) && !ECSSystem::HasComponent<StaticTag>(parent))
                    return false;
            }
            else if (std::ranges::any_of(hierarchy->children, [&](EntityHandle child)
            {
                return !changed.contains(child) && ECSSystem::HasComponent<StaticTag>(child);
            }))
                return false;
        }

        // 検証を通った一覧は、構造変更中でなければ付け外しに失敗しない
        for (const auto entity : entities)
        {
            [[maybe_unused]] const bool applied = isStatic ? ECSSystem::AddComponent<StaticTag>(entity) :
                ECSSystem::RemoveComponent<StaticTag>(entity);
            assert(applied);
        }

        // Staticになった行はRunで走査されないため、Dirtyのまま残らないよう変更した部分木の最上位から確定する
        if (isStatic)
        {
            for (const auto entity : entities)
            {
                if (!changed.contains(EntityHierarchy::GetParent(entity)))
                    SettleStatic(entity);
            }
        }
        return true;
    }

    std::optional<std::vector<EntityHandle>> TransformProcess::SetStatic(EntityHandle entity, bool isStatic)
    {
        if (!Resolve(entity))
            return std::nullopt;

        auto changes = CollectStaticChanges(entity, isStatic);
        if (!ApplyStaticChanges(changes, isStatic))
            return std::nullopt;
        return changes;
    }
}