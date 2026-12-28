# Asset

`HestiaGame::Assets` から、`Mesh`、`Texture`、`Material`、`MaterialShader`、`Prefab` の型付き Facade を取得する。

| 操作 | API | 使い方 |
| --- | --- | --- |
| パスや組み込み名から取得する | `Assets::Load<T>(name)` | `Materials/Grass.material` のようなアセットルート相対パスか、組み込み名を渡す |
| 永続参照から取得する | `Assets::Load<T>(guid)` | `.meta` の GUID を `AssetGuid` で渡す |
| 取得結果を確認する | `asset.IsValid()` | 未設定や取得失敗は空の Facade。使用前に確認する |
| Prefab を配置する | `World::Instantiate(prefab)` | 取得した `Prefab` を [ECS](ECS/README.md) の API に渡し、生成したルート Entity を受け取る |

アセットの参照先はゲームの `Assets/` と SDK の `BuiltinAssets/`。Facade は Engine が所有するアセットを借りるため、取得元の GameRuntime の寿命内で使う。ゲームアセットを移動・改名するときは対応する `.meta` も一緒に移動し、GUID を維持する。

## Material の操作

| 操作 | API |
| --- | --- |
| Shader を取得・変更する | `GetShader()`、`SetShader(shader)` |
| Texture を取得・変更する | `GetTexture(name)`、`SetTexture(name, texture)` |
| 値を取得・変更する | `GetBool`／`SetBool`、`GetInt`／`SetInt`、`GetFloat`／`SetFloat`、`GetFloat2`／`SetFloat2`、`GetFloat3`／`SetFloat3`、`GetFloat4`／`SetFloat4`、`GetColor`／`SetColor`、`GetHDRColor`／`SetHDRColor`、`GetMatrix3x3`／`SetMatrix3x3`、`GetMatrix4x4`／`SetMatrix4x4` |

プロパティには Shader の定義と一致する名前・型を使う。プロパティの Setter は成功時に `true` を返す。Getter は取得に失敗した場合、値初期化した値を返す。Material を編集すると、同じ Material を参照する Renderer に変更が反映される。個体ごとの色は [MeshRenderer のインスタンス色](ECS/MeshRenderer.md) で設定する。 [Asset の公開ヘッダー](../../GameCore/Include/Facade/GameAssets.h)
