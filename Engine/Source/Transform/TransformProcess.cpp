/*=============================================================================

 File   : TransformProcess.cpp
 Desc   : Transformの階層更新とWorld変換を実装する

------------------------------------------------------------------------------

 Date   : 2026/11/05
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "Transform/TransformProcess.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

#include "ECS/ECSSystem.h"
#include "Log/Logger.h"

namespace Hestia
{
    namespace
    {
        Vector3 Basis(const Matrix4x4_SIMD& matrix, size_t row)
        {
            return { matrix[row][0], matrix[row][1], matrix[row][2] };
        }

        Matrix4x4_SIMD RotationMatrix(const Quaternion& rotation)
        {
            return Quaternion_SIMD::Load(rotation).ToMatrix();
        }

        bool IsFinite(const Vector3& value)
        {
            return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
        }

        bool IsFinite(const Quaternion& value)
        {
            return std::isfinite(value.x) && std::isfinite(value.y) &&
                std::isfinite(value.z) && std::isfinite(value.w);
        }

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
    }

    ECSWorld* TransformProcess::Resolve(EntityHandle handle) noexcept
    {
        // 初期化済みの間だけWorldを借用する
        ECSSystem* system = ECSSystem::s_instance;
        if (system == nullptr || !system->m_isInitialized)
            return nullptr;

        // 操作のたびにHandleを引き直し、破棄予約済みのEntityを除く
        Entity* entity = system->m_world.GetEntity(handle);
        return entity != nullptr && !entity->IsDestroy() ? &system->m_world : nullptr;
    }

    EntityHandle TransformProcess::GetParent(EntityHandle entity)
    {
        auto* world = Resolve(entity);
        return world != nullptr ? GetParent(*world, entity) : EntityHandle{};
    }

    EntityHandle TransformProcess::GetParent(ECSWorld& world, EntityHandle entity)
    {
        return world.GetComponent<const TransformHierarchy>(entity)->m_parent;
    }

    std::span<const EntityHandle> TransformProcess::GetChildren(EntityHandle entity)
    {
        auto* world = Resolve(entity);
        if (world == nullptr)
            return {};
        return world->GetComponent<const TransformHierarchy>(entity)->m_children;
    }

    std::vector<EntityHandle> TransformProcess::GetAllHierarchy(EntityHandle root)
    {
        return GetAllHierarchy(std::span{ &root, 1 });
    }

    std::vector<EntityHandle> TransformProcess::GetAllHierarchy(std::span<const EntityHandle> roots)
    {
        auto* system = ECSSystem::s_instance;
        if (system == nullptr || !system->m_isInitialized)
            return {};
        auto& world = system->m_world;

        // PrefabのUndo/Redoで旧Handleと対応付けられるよう、登録順で幅優先に辿る
        std::vector<EntityHandle> entities;
        const auto appendLive = [&](EntityHandle handle)
        {
            const auto* entity = world.GetEntity(handle);
            if (entity != nullptr && !entity->IsDestroy())
                entities.push_back(handle);
        };
        for (const auto root : roots)
            appendLive(root);
        for (std::size_t index = 0; index < entities.size(); ++index)
        {
            const auto* hierarchy = world.GetComponent<const TransformHierarchy>(entities[index]);
            for (const auto child : hierarchy->m_children)
                appendLive(child);
        }
        return entities;
    }

    void TransformProcess::CollectRoots(std::vector<EntityHandle>& roots, std::vector<EntityHandle>* entities)
    {
        const auto* registry = ECSSystem::GetRegistry();
        if (registry == nullptr)
            return;

        // Chunkの列を直接読み、Scene保存に必要な全Handleも同じ走査で集める
        const std::array required{ *registry->GetId<TransformHierarchy>() };
        for (const auto* archetype : ECSSystem::QueryArchetypes(required))
        {
            const auto column = archetype->FindColumn(required.front());
            for (std::size_t index = 0; index < archetype->GetChunkCount(); ++index)
            {
                const auto& chunk = archetype->GetChunk(index);
                const auto rows = chunk.GetEntities();
                for (std::size_t row = 0; row < rows.size(); ++row)
                {
                    if (rows[row].IsDestroy())
                        continue;
                    const auto handle = rows[row].GetHandle();
                    const auto* hierarchy = static_cast<const TransformHierarchy*>(chunk.GetElement(column, row));
                    if (!hierarchy->m_parent.IsValid())
                        roots.push_back(handle);
                    if (entities != nullptr)
                        entities->push_back(handle);
                }
            }
        }
    }

    void TransformProcess::UnlinkFromParent(ECSWorld& world, EntityHandle entity, EntityHandle parent)
    {
        auto* hierarchy = world.GetComponent<TransformHierarchy>(parent);
        if (hierarchy != nullptr)
            std::erase(hierarchy->m_children, entity);
    }

    void TransformProcess::UnlinkDestroyed(ECSWorld& world, std::span<const EntityHandle> entities)
    {
        // 破棄予定の親子も参照できる間に、Handleを親の子一覧から外す
        for (const auto entity : entities)
        {
            const auto* hierarchy = world.GetComponent<const TransformHierarchy>(entity);
            if (hierarchy != nullptr && hierarchy->m_parent.IsValid())
                UnlinkFromParent(world, entity, hierarchy->m_parent);
        }
    }

    bool TransformProcess::SetParent(EntityHandle entity, EntityHandle parent, ParentMode mode)
    {
        // 自身と新しい親の生存状態を確認する。空の親は解除として扱う
        auto* world = Resolve(entity);
        if (world == nullptr)
        {
            Logger::Error("Transform Set requires a live Entity");
            return false;
        }
        if ((mode != ParentMode::KeepWorld && mode != ParentMode::KeepLocal) ||
            (parent != EntityHandle{} && Resolve(parent) != world))
        {
            Logger::Error("Transform received an invalid parent or ParentMode");
            return false;
        }

        // 新しい親から祖先を辿り、自身を見つけた場合は循環になるため拒否する
        for (auto ancestor = parent; ancestor.IsValid(); ancestor = GetParent(*world, ancestor))
        {
            if (ancestor == entity)
            {
                Logger::Error("Transform parent would form a cycle");
                return false;
            }
        }

        auto& hierarchy = *world->GetComponent<TransformHierarchy>(entity);
        if (hierarchy.m_parent == parent)
            return true;

        // 変更前に子一覧の容量を確保し、KeepWorldの逆算も旧階層のまま行う
        auto* newParent = parent.IsValid() ? world->GetComponent<TransformHierarchy>(parent) : nullptr;
        if (newParent != nullptr)
            newParent->m_children.reserve(newParent->m_children.size() + 1);
        auto& transform = *world->GetComponent<Transform>(entity);
        if (mode == ParentMode::KeepWorld)
        {
            const auto& oldWorld = EnsureWorld(*world, entity);
            const Vector3 position{ oldWorld[3][0], oldWorld[3][1], oldWorld[3][2] };
            if (!WriteWorld(*world, parent, transform, hierarchy, position, WorldRotation(*world, entity),
                WorldScale(*world, entity)))
                return false;
        }

        // リンクを更新し、新しい親でWorldを再計算するよう子孫まで無効化する
        if (hierarchy.m_parent.IsValid())
            UnlinkFromParent(*world, entity, hierarchy.m_parent);
        if (newParent != nullptr)
            newParent->m_children.push_back(entity);
        hierarchy.m_parent = parent;
        MarkWorldDirty(*world, transform, hierarchy);
        return true;
    }

    void TransformProcess::MarkWorldDirty(ECSWorld& world, Transform& transform,
        const TransformHierarchy& hierarchy)
    {
        // dirtyな枝は伝播済みで、再計算も親が先なので再通知は不要
        if (transform.m_worldDirty)
            return;

        // 自身のCacheを無効化し、生存中の子へ通知を伝える
        transform.m_worldDirty = true;
        for (EntityHandle child : hierarchy.m_children)
        {
            const Entity* entity = world.GetEntity(child);
            if (entity == nullptr || entity->IsDestroy())
                continue;

            MarkWorldDirty(world, *world.GetComponent<Transform>(child),
                *world.GetComponent<TransformHierarchy>(child));
        }
    }

    void TransformProcess::UpdateWorld(ECSWorld& world, Transform& transform,
        TransformCache& cache, const TransformHierarchy& hierarchy)
    {
        // Cacheが有効なら、親を検索せずに済む
        if (!transform.m_worldDirty)
            return;

        // Chunkの走査順に関係なく、合成に使う親のWorldを先に確定する
        const Matrix4x4_SIMD* parentWorld = nullptr;
        if (hierarchy.m_parent.IsValid())
            parentWorld = &EnsureWorld(world, hierarchy.m_parent);

        // 親だけが変わった場合はLocal行列を再利用する
        if (transform.m_localDirty)
        {
            const Vector3& scale = transform.m_localScale;
            const Vector3& position = transform.m_localPosition;
            transform.m_localMatrix = Matrix4x4_SIMD::Scaling(scale.x, scale.y, scale.z);
            transform.m_localMatrix *= RotationMatrix(transform.m_localRotation);
            transform.m_localMatrix.Translate(position.x, position.y, position.z);
            transform.m_localDirty = false;
        }

        // Localを親のWorldと合成し、書き込みが済んでからCacheを有効にする
        cache.m_worldMatrix = transform.m_localMatrix;
        if (parentWorld != nullptr)
            cache.m_worldMatrix *= *parentWorld;
        transform.m_worldDirty = false;
    }

    const Matrix4x4_SIMD& TransformProcess::EnsureWorld(ECSWorld& world, EntityHandle handle)
    {
        // 現在の列をHandleから解決し、PreRenderと同じ更新経路に渡す
        auto& transform = *world.GetComponent<Transform>(handle);
        auto& cache = *world.GetComponent<TransformCache>(handle);
        UpdateWorld(world, transform, cache, *world.GetComponent<TransformHierarchy>(handle));
        return cache.m_worldMatrix;
    }

    void TransformProcess::Run(size_t count, const Entity* entities, Transform* transforms,
        TransformCache* caches, const TransformHierarchy* hierarchies)
    {
        // activeにかかわらず列を走査し、破棄予約済みの行だけを除く
        ECSWorld& world = ECSSystem::s_instance->m_world;
        for (size_t index = 0; index < count; ++index)
        {
            if (entities[index].IsDestroy())
                continue;

            UpdateWorld(world, transforms[index],
                caches[index], hierarchies[index]);
        }
    }

    bool TransformProcess::WriteLocal(ECSWorld& world, Transform& transform,
        const TransformHierarchy& hierarchy, const Vector3& position,
        const Quaternion& rotation, const Vector3& scale)
    {
        // 途中まで書き換わらないよう、TRS一式を先に検証する
        if (!IsFinite(position) || !IsFinite(rotation) || !IsFinite(scale))
        {
            Logger::Error("Transform received a non-finite TRS");
            return false;
        }

        // 回転を正規化してLocalの正本を確定する
        transform.m_localPosition = position;
        transform.m_localRotation = rotation.Normalized();
        transform.m_localScale = scale;

        // 行列の再計算は遅延させ、子孫のWorldまで無効化する
        transform.m_localDirty = true;
        MarkWorldDirty(world, transform, hierarchy);
        return true;
    }

    bool TransformProcess::SetLocalTRS(Transform& transform, const TransformHierarchy& hierarchy,
        const Vector3& position, const Quaternion& rotation, const Vector3& scale)
    {
        // 列から操作する場合も、子孫への伝播に使うWorldが必要
        if (ECSSystem::s_instance == nullptr || !ECSSystem::s_instance->m_isInitialized)
        {
            Logger::Error("TransformProcess is unavailable before ECS initialization");
            return false;
        }

        return WriteLocal(ECSSystem::s_instance->m_world, transform, hierarchy,
            position, rotation, scale);
    }

    Quaternion TransformProcess::WorldRotation(ECSWorld& world, EntityHandle handle)
    {
        // 拡縮の影響を受けないよう、Local回転を子から親の順に合成する
        Quaternion rotation = Quaternion::Identity();
        while (handle.IsValid())
        {
            rotation = (rotation * world.GetComponent<Transform>(handle)->m_localRotation).Normalized();
            handle = world.GetComponent<TransformHierarchy>(handle)->m_parent;
        }
        return rotation;
    }

    Vector3 TransformProcess::ScaleFactors(ECSWorld& world, EntityHandle parent,
        const Quaternion& localRotation, const Quaternion& worldRotation)
    {
        // Local拡縮を掛ける前の基底に親の変換を適用し、各軸の倍率を求める
        Matrix4x4_SIMD basis = RotationMatrix(localRotation);
        if (parent.IsValid())
            basis *= EnsureWorld(world, parent);
        return SignedLengths(basis, RotationMatrix(worldRotation));
    }

    Vector3 TransformProcess::WorldScale(ECSWorld& world, EntityHandle handle)
    {
        const auto& transform = *world.GetComponent<Transform>(handle);
        const Vector3 factors = ScaleFactors(world,
            world.GetComponent<TransformHierarchy>(handle)->m_parent,
            transform.m_localRotation, WorldRotation(world, handle));
        return { transform.m_localScale.x * factors.x,
            transform.m_localScale.y * factors.y, transform.m_localScale.z * factors.z };
    }

    bool TransformProcess::TryLocalPosition(const Matrix4x4_SIMD& parentWorld,
        const Vector3& worldPosition, Vector3& localPosition)
    {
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

    bool TransformProcess::WriteWorld(ECSWorld& world, EntityHandle parent, Transform& transform,
        const TransformHierarchy& hierarchy, const Vector3& position,
        const Quaternion& rotation, const Vector3& scale)
    {
        const auto warnAndFail = []
        {
            Logger::Warning("Transform could not convert World TRS to finite Local TRS");
            return false;
        };

        if (!IsFinite(position) || !IsFinite(rotation) || !IsFinite(scale))
            return warnAndFail();

        if (!parent.IsValid())
            return WriteLocal(world, transform, hierarchy, position, rotation, scale);

        // 親の変換を逆算できない場合は、どのLocal成分も変更しない
        Vector3 localPosition;
        if (!TryLocalPosition(EnsureWorld(world, parent), position, localPosition))
            return warnAndFail();

        // 親の回転を除いた基底から、Localの各軸にかかる倍率を求める
        const Quaternion worldRotation = rotation.Normalized();
        const Quaternion parentRotation = WorldRotation(world, parent);
        const Quaternion localRotation = (worldRotation * parentRotation.Inversed()).Normalized();
        const Vector3 factors = ScaleFactors(world, parent, localRotation, worldRotation);
        if (!IsFinite(factors) || factors.x == 0.0f || factors.y == 0.0f || factors.z == 0.0f)
            return warnAndFail();

        const Vector3 localScale = scale / factors;
        if (!IsFinite(localRotation) || !IsFinite(localScale))
            return warnAndFail();

        return WriteLocal(world, transform, hierarchy, localPosition, localRotation, localScale);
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
    void MoveTransform(size_t count, const Entity* entities, Transform* transforms)
    {
        for (size_t index = 0; index < count; ++index)
        {
            if (!entities[index].IsActive())
                continue;

            transforms[index].m_localDirty = true;
            transforms[index].m_worldDirty = true;

            transforms[index].m_localRotation = Quaternion::EulerToQuat({ 0.0f, 0.0f, 0.01f }) * transforms[index].m_localRotation;
        }
    }
}
