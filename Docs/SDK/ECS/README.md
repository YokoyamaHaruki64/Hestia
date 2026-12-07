# ECS

`HestiaGame::World` で Entity を操作し、Entity に対応する公開 Process の Facade を取得する。操作は GameRuntime と同じスレッドで行う。

## Entity の操作

| 操作 | API |
| --- | --- |
| 生成する | `World::CreateEntity()`。生成された Entity の `EntityHandle` を返す |
| Prefab を配置する | `World::Instantiate(prefab)`。成功時はルート Entity の Handle、失敗時は無効 Handle |
| 破棄を予約する | `World::DestroyEntity(entity)`。実体の破棄はフレーム末尾 |
| Active を取得・変更する | `World::IsActive(entity)`、`World::SetActive(entity, active)` |
| 名前・タグを設定する | `World::SetName(entity, name)`、`World::SetTag(entity, tag)` |
| 名前・タグで検索する | `World::FindFirstEntityByName(name)` は一致する一件、`World::FindEntitiesByTag(tag)` は一致する Entity の一覧を返す |

## 公開 Process の操作

| 操作 | API |
| --- | --- |
| 操作用 Facade を取得する | `World::GetProcess<T>(entity)` |
| 対応する Process に必要な Component を追加する | `World::AddProcess<T>(entity)`。すでに存在する Component の値は維持される |
| 対応する Process に参加中の Entity を探す | `World::FindEntitiesWithProcess<T>()` |

`T` には `Transform` や `MeshRenderer` を指定する。Facade で操作する前に `IsValid()` で対象の Entity と Component を利用できるか確認する。Component の追加が保留される場合は、ECS が構成を反映した後に操作できる。

- [Transform Process](Transform.md) で座標変換と親子関係を操作する。
- [MeshRenderer Process](MeshRenderer.md) で Entity ごとの Mesh 描画を設定する。
- Entity に付いた Script の操作は [C++ Script](../Script.md) を参照する。 [World の公開ヘッダー](../../../GameCore/Include/Runtime/World.h)
