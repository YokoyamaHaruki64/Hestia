# AssetメタデータとMetaTool

元Assetに隣接する `.meta` を永続IDの管理元とする。メタデータの形式、GUIDの発行、読み書き、走査は Engine の Asset 管理で定義し、AssetDB と開発ツールで共用する。

[AssetDBの設計](AssetDB.md) ・ [C++ Scriptのコード生成](../GameRuntime/CppScript.md)

## ファイル形式

元ファイル名に `.meta` を付ける。たとえば `Assets/Textures/Icon.png` に対して `Assets/Textures/Icon.png.meta` を置く。元ファイルと `.meta` はセットでバージョン管理し、移動や改名でもセットを維持する。

```yaml
version: 1
type: Texture
guid: 2db48ec9-7a6f-49a2-8c79-73639d0a8572
```

| 項目 | 契約 |
| --- | --- |
| `version` | メタデータ形式のバージョン。新規作成時は `1` を書く。既存ファイルで省略されている場合は `1` として読み、未知のバージョンはエラーにする。 |
| `type` | 元ファイルの拡張子に対応するAsset型。既存ファイルの型も対応表と照合する。 |
| `guid` | 元ファイルに割り当てた128bitの永続ID。ハイフン付きの文字列で保存する。 |

拡張子と型の対応表は `AssetMetadata.cpp` に一つ置く。照合時は拡張子を小文字に揃える。

| 拡張子 | 型 |
| --- | --- |
| `.png` | `Texture` |
| `.matsh` | `MaterialShader` |
| `.material` | `Material` |
| `.mesh` | `Mesh` |
| `.prefab` | `Prefab` |
| `.scene` | `Scene` |
| `.cpp` | `Script` |

HDRとShadingModelの導入時に、次を足す。まだ実装していない。

- 拡張子`.litsh`（`LightingShader`）と`.scrsh`（`ScreenEffectShader`）。 [LightingShader](../Graphics/LightingShader.md) ・ [ScreenEffectShader](../Graphics/ScreenEffectShader.md)
- Textureの`.meta`に、リニアのデータとして読む指定。省略時は色のテクスチャとしてsRGBで読む。 [テクスチャと画面出力](../Graphics/HybridPipeline.md#テクスチャと画面出力)

## 共通処理の責務

- `.meta` のUTF-8 YAMLと型付きデータを相互変換し、形式・バージョン・型・IDを検証する。YAMLの読み書きには既存のRapidYAMLを使う。
- GUID の発行と文字列との相互変換を扱う。Prefab、Scene、Generator は同じ GUID 表記を使う。`AssetGuid` の値型は公開 Asset 型として定義する。 [公開 Asset 型](../GameRuntime/APIArchitecture.md#script-に公開する型と操作)
- Assetルートと拡張子の絞り込みを受け取り、走査・検証・不足分の作成を行う。成功時に元ファイルのルート相対パス、型、GUIDを呼び出し側に返す。

操作の宣言は `Engine/Include/Asset/AssetMetadata.h` に置く。実装は `Engine/Source/Asset/AssetMetadata.cpp` に集約し、既存の `Engine.vcxproj`、`MetaTool.vcxproj`、`GameCodeGenerator.vcxproj` の `ClCompile` で同じファイルを参照する。各プロジェクトが自身の出力にその実装を組み込む。

## 走査と作成の順序

1. Assetルートを再帰的に走査し、指定された拡張子と対応する `.meta` を集める。絞り込みが空なら、対応表の全拡張子を対象にする。
2. 元ファイルごとに `.meta` の有無を調べる。既存ファイルを読み、YAML、必須項目、型、GUIDを検証する。検証に失敗した項目は、パスと理由を診断に加えて結果から除き、走査を続ける。`.mesh`、`.material`、`.prefab` とSDK Assetで `.meta` が不足している項目も同じく除く。
3. 走査対象内でGUIDが重複した項目は、どれが正しいか決められないため、重複したすべてを診断に加えて結果から除く。
4. 既存の `.meta` を検証した後、残った元ファイルに不足分を発行する。書き込めなかった項目は診断に加えて結果から除く。
5. 走査結果を返す。元ファイルが存在しない `.meta` は警告を出し、ファイルを保持したまま結果から除く。

項目ごとの失敗では処理を止めない。Assetルートを読めないなど走査そのものができない場合だけ、診断を返して処理を止める。作成に成功した `.meta` は残し、次回の実行で同じGUIDを使う。

## 呼び出し経路

### MetaTool

リポジトリルートから実行し、`Assets/` を走査する。`--ext` は複数回指定でき、登録されていない拡張子の指定はエラーにする。結果から除いた項目が1件もなければ終了コードは `0`、除いた項目があるか走査できなかった場合は非ゼロとする。除いた項目があっても、残りの不足分の `.meta` は作成する。

| コマンド | 対象 |
| --- | --- |
| `MetaTool.exe` | 対応表の全拡張子 |
| `MetaTool.exe --ext .cpp` | `Assets/` 配下の `.cpp` |
| `MetaTool.exe --ext .cpp --ext .scene` | `Assets/` 配下の `.cpp` と `.scene` |

GameビルドではGeneratorが `MetaTool.exe --ext .cpp` を実行し、メタデータを検証・補完する。拡張子を絞った場合の重複検査はその走査対象に適用し、Asset全体での重複は全拡張子の走査で検出する。

### GameCodeGenerator

生成対象は Game プロジェクトに登録された Script。再生成が必要な Script の `.meta` を `AssetMetadata::Read` で読み、取得した GUID を型登録コードに埋め込む。キャッシュが有効な Script は保存済みの GUID を使う。MetaTool と Generator は診断を標準エラー出力に書く。 [生成とキャッシュ](../GameRuntime/CppScript.md#差分キャッシュ)

### AssetDB

Engine起動時は、AssetDBが `AssetMetadata::Scan` を直接呼び、返された一覧からパスとGUIDの索引を構築する。走査とメタデータの読み取りはこの呼び出しで完結し、除いた項目は`Error`、警告は`Warning`で Engine のログへ出す。走査できない場合は`Logger::Fatal`で終了する。 [AssetDB](AssetDB.md)

Importerと新規保存はGUIDを発行し、共通のメタデータ書き込み処理で .meta を作る。モデル素材の拡張子は索引の対象外。 [モデルの分割インポート](ModelImportProposal.md)
