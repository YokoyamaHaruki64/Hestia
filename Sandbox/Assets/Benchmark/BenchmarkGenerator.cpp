HEADER_BEGIN
#include <vector>

#include "H_Script.h"

// 並列化の前後で同じ負荷を比べるため、パラメータに従ってCubeを格子状に生成し、選んだ木を毎フレーム回す
class BenchmarkGenerator
{
public:
    void OnStart(EntityHandle self);
    void Update(EntityHandle self);

private:
    SERIALIZE() int m_count = 100000;               // 生成するCubeの総数
    SERIALIZE() int m_columns = 100;                // X方向の個数
    SERIALIZE() int m_rows = 25;                    // Y方向の個数。Z方向の個数は総数から決まる
    SERIALIZE() float m_spacing = 10.0f;
    SERIALIZE() float m_scale = 5.5f;
    SERIALIZE() bool m_isStatic = false;            // trueなら全CubeをStaticにし、回さない
    SERIALIZE() float m_movingRatio = 1.0f;         // 毎フレーム回す木の割合（0〜1）。回した木は全体がDirtyになる。Play中の変更も反映する
    SERIALIZE() int m_treeDepth = 1;                // 木の段数。1なら親子なし
    SERIALIZE() int m_treeFanout = 1;               // 1つの親が持つ子の数。1なら鎖
    SERIALIZE() int m_materialCount = 1;            // 不透明Materialの種類数（1〜32）
    SERIALIZE() float m_transparentRatio = 0.0f;    // 透明Materialにする割合（0〜1）
    std::vector<Transform> m_roots;                 // 生成した木の根。Staticなら空
    std::vector<Transform> m_movingRoots;
    float m_appliedMovingRatio = -1.0f;             // m_movingRootsを選んだときの割合。負は未選択
};
HEADER_END

SOURCE_BEGIN
#include <string>
#include <utility>

namespace
{
    constexpr int MAX_MATERIAL_COUNT = 32;
    const Quaternion ROTATION_PER_UPDATE = Quaternion::EulerToQuat({ 0.05f, 0.0f, 0.08f });

    // 割合に応じて、番号の列から均等に間引いて選ぶ
    bool IsPicked(int index, float ratio)
    {
        return static_cast<int>((index + 1) * ratio) > static_cast<int>(index * ratio);
    }
}

void BenchmarkGenerator::OnStart(EntityHandle self)
{
    // シーンで指定した値を確かめ、範囲外なら何も作らない
    if (m_count <= 0 || m_columns <= 0 || m_rows <= 0 || m_treeDepth <= 0 || m_treeFanout <= 0 ||
        m_materialCount <= 0 || m_materialCount > MAX_MATERIAL_COUNT ||
        m_movingRatio < 0.0f || m_movingRatio > 1.0f || m_transparentRatio < 0.0f || m_transparentRatio > 1.0f)
    {
        Logger::Error("BenchmarkGenerator: invalid parameters");
        return;
    }

    // MeshとMaterialは全Cubeで共有し、Materialの種類数だけBatchが分かれるようにする
    const auto mesh = Assets::Load<Mesh>("Cube");
    const auto transparent = Assets::Load<Material>("Benchmark/Materials/Bench_Transparent.material");
    std::vector<Material> opaques;
    for (int index = 0; index < m_materialCount; ++index)
    {
        const auto number = std::to_string(index);
        opaques.push_back(Assets::Load<Material>("Benchmark/Materials/Bench_" + std::string(2 - number.size(), '0') + number + ".material"));
        if (!opaques.back().IsValid())
        {
            Logger::Error("BenchmarkGenerator: Bench_" + number + " material is missing");
            return;
        }
    }
    if (!mesh.IsValid() || (m_transparentRatio > 0.0f && !transparent.IsValid()))
    {
        Logger::Error("BenchmarkGenerator: Cube mesh or transparent material is missing");
        return;
    }

    // 木の節点を幅優先で番号付けし、親の番号を (節点 - 1) / 子の数 で引けるようにする
    int nodesPerTree = 0;
    for (int depth = 0, width = 1; depth < m_treeDepth; ++depth, width *= m_treeFanout)
        nodesPerTree += width;

    // 生成役の位置を格子の中心にし、1つのシーンに複数の生成役を並べられるようにする
    const auto center = World::GetProcess<Transform>(self).GetWorldPosition();
    const int layers = (m_count + m_columns * m_rows - 1) / (m_columns * m_rows);
    const auto rotation = Quaternion::EulerToQuat({ 0.5f, 0.65f, 0.0f });
    std::vector<Transform> created;
    created.reserve(m_count);
    std::vector<Transform> roots;
    for (int index = 0; index < m_count; ++index)
    {
        const auto cube = World::CreateEntity();
        const int column = index % m_columns;
        const int row = index / m_columns % m_rows;
        const int layer = index / (m_columns * m_rows);
        const Vector3 position{
            center.x + (column - (m_columns - 1) * 0.5f) * m_spacing,
            center.y + (row - (m_rows - 1) * 0.5f) * m_spacing,
            center.z + (layer - (layers - 1) * 0.5f) * m_spacing,
        };
        const auto& material = IsPicked(index, m_transparentRatio) ? transparent : opaques[index % m_materialCount];
        auto transform = World::GetProcess<Transform>(cube);
        auto renderer = World::GetProcess<MeshRenderer>(cube);
        if (!cube.IsValid() || !transform.SetLocalPosition(position) || !transform.SetLocalScale({ m_scale, m_scale, m_scale }) ||
            !transform.SetLocalRotation(rotation) || !World::AddProcess<MeshRenderer>(cube) ||
            !renderer.SetMesh(mesh) || !renderer.SetMaterial(0, material))
        {
            Logger::Error("BenchmarkGenerator: could not create Cube " + std::to_string(index));
            return;
        }

        // 置いた位置を保ったまま、同じ木の親へ付ける
        const int node = index % nodesPerTree;
        if (node == 0)
            roots.push_back(transform);
        else if (!transform.SetParent(created[index - node + (node - 1) / m_treeFanout]))
        {
            Logger::Error("BenchmarkGenerator: could not parent Cube " + std::to_string(index));
            return;
        }
        created.push_back(transform);
    }

    // Staticは木ごとに切り替える。Dynamicなら根を残し、回す木はUpdateで割合から選ぶ
    const auto treeCount = roots.size();
    if (m_isStatic)
    {
        for (int index = 0; index < static_cast<int>(roots.size()); ++index)
        {
            if (!roots[index].SetStatic(true))
            {
                Logger::Error("BenchmarkGenerator: could not make tree " + std::to_string(index) + " static");
                return;
            }
        }
    }
    else
        m_roots = std::move(roots);

    Logger::Log("BenchmarkGenerator spawned " + std::to_string(m_count) + " cubes in " + std::to_string(treeCount) + " trees");
}

void BenchmarkGenerator::Update(EntityHandle)
{
    // 割合がInspectorやリモート操作で変わったら、回す木を選び直す
    if (m_movingRatio != m_appliedMovingRatio)
    {
        m_movingRoots.clear();
        for (int index = 0; index < static_cast<int>(m_roots.size()); ++index)
        {
            if (IsPicked(index, m_movingRatio))
                m_movingRoots.push_back(m_roots[index]);
        }
        m_appliedMovingRatio = m_movingRatio;
        Logger::Log("BenchmarkGenerator: moving " + std::to_string(m_movingRoots.size()) + " of " +
            std::to_string(m_roots.size()) + " trees");
    }

    for (auto& root : m_movingRoots)
        root.Rotate(ROTATION_PER_UPDATE, Hestia::Space::Self);
}
SOURCE_END
