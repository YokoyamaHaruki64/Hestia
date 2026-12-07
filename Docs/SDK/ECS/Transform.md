# Transform Process

`World::GetProcess<Transform>(entity)` で、Entity の位置、回転、拡縮、親子関係を操作する。Local は親を基準とする値、World は Scene の座標系での値。Setter の戻り値で変更できたか確認する。

| 操作 | API |
| --- | --- |
| Local の位置・回転・拡縮を取得・設定する | `GetLocalPosition`／`SetLocalPosition`、`GetLocalRotation`／`SetLocalRotation`、`GetLocalScale`／`SetLocalScale` |
| World の位置・回転・拡縮を取得・設定する | `GetWorldPosition`／`SetWorldPosition`、`GetWorldRotation`／`SetWorldRotation`、`GetWorldScale`／`SetWorldScale`。World 拡縮は符号付きの近似値 |
| World 行列を取得・設定する | `GetWorldMatrix()`、`SetWorldMatrix(matrix)`。型は `Matrix4x4_SIMD`。設定時は World TRS に近似する |
| 移動・回転・拡縮を加える | `Translate(delta, space)`、`Rotate(delta, space)` は `Space::World` または `Space::Self` を指定する。既定は World。`Scale(factor)` は Local 拡縮に成分ごとの倍率を掛ける |
| 自身の方向を取得する | `Forward()`、`Up()`、`Right()` |
| 親と直属の子を調べる | `GetParent()` は親の `Transform`、`GetChildren()` は直属の子の `EntityHandle` 一覧 |
| 親を差し替える・解除する | `SetParent(parent, mode)`。既定の `ParentMode::KeepWorld` は World 位置・回転・近似拡縮を維持する。`KeepLocal` は Local TRS を維持する。空の `Transform{}` は親解除 |

たとえば親の拡縮がゼロで座標を逆算できない場合、`SetWorldPosition` や `SetWorldMatrix` は `false` を返して元の Local 値を維持する。Facade の取得や有効性確認は [ECS の共通操作](README.md) を参照する。 [Transform の公開ヘッダー](../../../GameCore/Include/ECSFacade/Transform.h)
