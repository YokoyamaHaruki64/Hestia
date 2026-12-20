# MeshRenderer Process

`World::GetProcess<MeshRenderer>(entity)` で、Entity の描画設定を操作する。対象に必要な Component がなければ、先に `World::AddProcess<MeshRenderer>(entity)` を使う。

| 操作 | API | 使い方 |
| --- | --- | --- |
| Renderer の描画設定を有効・無効にする | `IsActive()`、`SetActive(active)` | Renderer 自身の設定を扱う。Entity の Active は `World` で扱う |
| Mesh を取得・設定する | `GetMesh()`、`SetMesh(mesh)` | [Asset](../Asset.md) で取得した `Mesh` を設定する。空の `Mesh{}` で解除する |
| MaterialSlot の数を取得する | `GetMaterialCount()` | 空スロットを含む |
| MaterialSlot ごとの Material を取得・設定する | `GetMaterial(slot)`、`SetMaterial(slot, material)` | `slot` は 0 始まり。設定先まで必要に応じて空スロットを挟んで配列を広げる。既存スロットに空の `Material{}` を渡すと解除できる |
| 個体別の値を設定・解除する | `SetInstanceFloat(name, value)`・`SetInstanceFloat4`・`SetInstanceColor`など型別の関数、`RemoveInstanceProperty(name)`、`ClearInstanceProperties()` | Shader のプロパティ名と型で Renderer 個体の値を上書きする（型は Material の Setter と同じ。Texture は対象外）。実際の見え方は使用中の Shader がこの値をどう使うかで決まる |

`IsValid()` で操作対象を確認し、Setter の戻り値で変更の成否を確認する。 [MeshRenderer の公開ヘッダー](../../../GameCore/Include/ECSFacade/MeshRenderer.h)
