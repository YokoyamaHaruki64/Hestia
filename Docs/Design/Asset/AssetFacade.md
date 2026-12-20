# Game 向け Asset Facade

Game に公開する Asset 型を `HestiaGame` の型付き Facade に揃える。対象は `Mesh`、`Material`、`MaterialShader`、`Texture`、`Prefab` とする。Engine 側の実体は従来どおり AssetSystem が所有する。 [AssetSystem](../AssetSystem.md) ・ [Game API の境界](../GameRuntime/APIArchitecture.md)

## 保持する値と寿命

各 Facade は対応する Engine 型の `AssetHandle<T>` と、解決済み実体への非所有ポインタを持つ。パスまたは GUID から Asset を取得するときに、Handle とポインタを一度解決して組にする。未設定の Facade は空の Handle とポインタを持つ。

解決済みのポインタ（`Hestia::Material*`など）は、Asset APIの関数テーブル経由でEngineへ返すだけの不透明な値として扱い、Game側で実体の中身を読まない。Assetのアンロードを導入する時点で、Handleだけを持つ形へ移す。

Facade の利用期間は、接続元 GameRuntime と実体を所有する AssetSystem の生存期間内とする。Facade のコピーや破棄で Asset の寿命は変わらない。

## Game からの利用

Game 向け API は、引数と戻り値のうち Asset を表す値を対応する Facade 型に揃える。たとえば `MeshRenderer::GetMesh()` は `Mesh` を返し、`SetMesh(mesh)` にはその値をそのまま渡せる。`World::Instantiate(prefab)` は `Prefab` を受け取り、配置した Entity の `EntityHandle` を返す。

| 操作 | Game 側の Asset 型 | Engine への受け渡し |
| --- | --- | --- |
| 明示ロードを公開する場合の `Assets::Load<T>` | 戻り値は要求した Asset の Facade | 解決した Handle と実体から Facade を組み立てる |
| `MeshRenderer::GetMesh`／`SetMesh` | 戻り値・引数は `Mesh` | Mesh の Handle を使う |
| `MeshRenderer::GetMaterial`／`SetMaterial` | 戻り値・引数は `Material` | Material の Handle を使う |
| `World::Instantiate` | 引数は `Prefab` | Prefab の Handle を使う |
| `Material::GetShader`／`SetShader` | 戻り値・引数は `MaterialShader` | 解決済みの Material と MaterialShader の実体を使う |
| `Material::GetTexture`／`SetTexture` | 戻り値・引数は `Texture` | 解決済みの Material の実体と Texture の Handle を使う |
| `MeshRenderer::SetInstanceFloat`／`SetInstanceFloat3`／`SetInstanceColor`など | 引数は型別の値 | Facadeが`MaterialPropertyValue`へ変換し、`MeshRendererAPI::SetInstanceProperty`を呼ぶ |
| `MeshRenderer::RemoveInstanceProperty`／`ClearInstanceProperties` | 引数はプロパティ名またはID、またはなし | 同名の`MeshRendererAPI`の関数を呼ぶ |

Scriptに見えるMaterialのプロパティ操作は、型別の関数で公開する。`Material`は`SetFloat`・`SetFloat3`・`SetColor`・`SetTexture`などを持ち、`MeshRenderer`のインスタンスごとのプロパティも同じ命名の`SetInstanceFloat`・`SetInstanceFloat3`・`SetInstanceColor`などで設定する。Engine側の`Material`と`InstancePropertyBlock`は値の型を問わない`SetProperty`系の関数だけを持つため、型別の値との変換はFacadeが行う。解決済みポインタをAsset APIの関数テーブル経由で渡すため、操作のたびにHandleからMaterialを引く処理を省ける。操作に必要な型変換は Facade が担当し、Asset の所有、登録情報、描画資源の管理は AssetSystem と GraphicsSystem が担当する。

## AssetAPI の関数テーブル

| テーブル | 変更内容 |
| --- | --- |
| `Operations<Material>` | 既存の型別テーブルを新たに使う。パスでの `Load`、GUID での `LoadByReference`、実体取得の `Get`、GUID 逆引きの `GetGuid` を接続する |
| `Operations<MaterialShader>` | 同じ4関数を接続する |
| `MaterialOperations` | `AssetAPI` に Material 固有の操作を追加する。プロパティの読み書き2関数と、Shader の取得・設定2関数を持つ |
| 既存の `Operations<Mesh>`、`Operations<Texture>`、`Operations<Prefab>` | 保存用の `GetGuid(AssetHandle<T>)` を追加する。ロードと実体取得は既存の関数を使う |
| 全型の`Operations<T>` | 名前を付けた実行時登録の`Register`を持たない。Engine側の`AssetSystem::Register(name, T*)`を撤去したため、Gameから実行時に作ったAssetを登録する操作も公開しない |

`GetGuid` は Engine 側の `AssetSystem::GetReference<T>` に接続する。Game 側の Material のロードは `Operations<Material>` に揃える。Game からの `World::Instantiate`、`MeshRenderer::SetMesh`／`SetMaterial` はそれぞれ既存の Engine 側 API へ Handle を渡す。

`Get(handle)` と `GetGuid(handle)` は GameCore 内部の入口とする。Facade の組み立ては前者で Handle から実体を一度取得し、保存処理は後者で Handle から GUID を得る。Game に公開する Asset の取得結果は Facade で返す。

```cpp
struct MaterialOperations
{
    bool (*GetProperty)(const Material*, MaterialPropertyID, MaterialPropertyValue& out);
    bool (*SetProperty)(Material*, MaterialPropertyID, const MaterialPropertyValue&);
    AssetHandle<MaterialShader> (*GetShader)(const Material*);
    void (*SetShader)(Material*, MaterialShader*);
};
```

`SetFloat`、`SetColor`、`SetTexture` などは同じ `SetProperty` を使う。取得側は `GetProperty` の出力値を Game 側で対応する型に戻す。Shader の取得では受け取った Handle を `Operations<MaterialShader>` で解決して Facade にする。

プロパティ名から ID への変換には、Engine と Game が共有する既存の `StringToHash` を使う。境界で共有する型は `MaterialPropertyID` と `MaterialPropertyValue` とし、Shader の反射情報や GPU 配置は Engine 内で扱う。`MaterialPropertyValue`はDLLのテーブルの中だけで使い、Scriptに見えるFacadeの関数には出さない。 [現行の AssetAPI](../../../Engine/Include/API/AssetAPI.h) ・ [Material のプロパティ型](../../../Engine/Include/Asset/MaterialProperty.h)

## 保存・復元と型検証

Script は既存の `SERIALIZE()` に Facade 型のメンバーを指定できる。

```cpp
SERIALIZE() Mesh m_mesh;
SERIALIZE() Material m_material;
SERIALIZE() MaterialShader m_shader;
SERIALIZE() Prefab m_prefab;
```

保存時は Handle から `AssetGuid` を取得し、Scene・Prefab の既存の参照形式で記録する。空の Facade は `null` とする。Scene・Prefab の復元時は、GameCore が GUID を宣言された Asset 型で解決して Facade を組み立てる。Script は復元済みの値をそのまま使える。 [Script のシリアライズ](../Serialize/ScriptSerialization.md)

生成コードはメンバーの `decltype` から期待する Asset 型を求め、Inspector 用のフィールド情報に載せる。Inspector はドロップされた GUID が指す Asset の型を AssetDB で照合してから、代入を依頼する。 [Asset Browser のウィンドウ連携](../Editor/AssetBrowser.md#ウィンドウ間の-asset-ドロップ)

## 実行中の明示ロード

Game が実行時にパスや GUID を決める用途では、Facade を取得する `Load<T>()` と、先にキャッシュへ入れる `Preload<T>()` を公開候補とする。`Preload` を提供する場合は、既存の同期ロードを使い、成否を返す。公開範囲と採否は実行時の用途に合わせて決める。

## Script の区別

AssetDB に登録される Script の .cpp は、アタッチする Script 型を GUID で識別する。特定の Entity に付いた Script 実体は、GameRuntime が管理し、Game コードは既存の `ScriptRef<T>` で操作する。 [ScriptRef の宣言](../../../GameCore/Include/Runtime/ScriptRef.h)
