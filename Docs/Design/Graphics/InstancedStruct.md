# 自由定義`[InstancedStruct]`と全3D自動インスタンシングの設計

## 目的とスコープ

Phase 2（[Bindless移行](Bindless.md)）およびPhase 3（[`RenderWorld`とカリング](RenderWorld.md)）の完了を前提とする後続設計を定める。全3Dシェーダーを単一のインスタンシング経路（Root SRV `t0`＋`StructuredBuffer`）へ統一し、`PerObjectBuffer`（`b4`）および`if (IsInstancing())`分岐を撤去するとともに、シェーダーごとの任意`[InstancedStruct]`と`InstancePropertyBlock`による個体別データ管理を導入する。

### スコープ外（後続課題）

- **StaticのVRAM常駐＋インダイレクション**：将来のGPU Driven化と合わせて検討する（本設計ではカリング・ソート後の可視分をバッチ単位でUpload領域へ並べて描画する）。
- **`[InstancedStruct]`内の`Texture2D`フィールド**：まずHLSL組み込み数値型のみを対象とする。
- **`MaterialPropertyBlock`本体**：将来同じID / 名前規約で拡張できる基盤を本設計の`InstancePropertyBlock`で整え、マテリアル単位オーバーライド自体は別トピックとする。

## シェーダー規約とコンパイラ自動挿入

### `.matsh`構文

`[InstancedStruct]`は`Properties`と同じ階層（`MaterialShader`直下）に最大1つ宣言する。

```hlsl
MaterialShader "Hestia/CustomInst"
{
    RenderType = Forward;
    RenderQueue = Geometry;

    [InstancedStruct]
    struct InstanceData
    {
        float4 color = (1, 1, 1, 1);
        float dissolve = 0.0;
    };
    ...
}
```

- **色**：`float4`のフィールドには、`Color`と`HDRColor`の上書き値も書ける。`HDRColor`は段数を掛けたリニアの色になる。
- **既定値**：`Properties`と同形式（例：`float4 color = (1, 1, 1, 1);`、省略時はゼロ初期化）を指定できる。パーサで既定値とフィールド順を読み取り、HLSL出力時には`= ...`を除去する。
- **対応型**：`MaterialPropertyValue`の数値系に対応するHLSL組み込み型（`bool`・`int`・`float`・`float2`・`float3`・`float4`・`float3x3`・`float4x4`）のみとする。
- **予約フィールド名**：先頭にエンジンが自動挿入する`worldMatrix`をユーザーが自前で宣言した場合はパーサでエラーとする。
- **省略時**：`[InstancedStruct]`を省略したシェーダーでは、コンパイラが固定名`_HestiaInstanceData`で`worldMatrix`のみの構造体を自動生成する。

### 宣言の生成（`SHARED_HLSL`直前）

ここで生成するのは構造体定義・バッファ宣言・VSからPSへ渡すエンジンの値だけとし、取得用マクロやヘルパ関数は`Common.hlsl`側へ分離する。

```hlsl
struct _HestiaVaryings
{
    nointerpolation uint instanceID : HESTIA_INSTANCE_ID;
    /* GBufferのPassだけ、今と前フレームのクリップ座標が続く */
};
static _HestiaVaryings __hestia;
#define __hestia_instanceID __hestia.instanceID

struct <StructName>
{
    row_major float4x4 worldMatrix;
    /* カスタムフィールド（省略時はなし） */
};
StructuredBuffer<<StructName>> Instances : register(t0);
```

### `Common.hlsl`の取得マクロ・ヘルパ関数

旧`PerObjectBuffer`（`b4`）および裸のグローバル名`world`を撤去し、座標変換とインスタンス参照を[Common.hlsl](../../../BuiltinAssets/Shaders/Common.hlsl)へ集約する。

```hlsl
#define FETCH_INSTANCE_DATA() (Instances[__hestia_instanceID])

float4x4 GetWorldMatrix()
{
    return Instances[__hestia_instanceID].worldMatrix;
}
```

| 関数 | 用途 |
| --- | --- |
| `TransformLocalToWorld(position)`、`TransformWorldToClip(position)` | 頂点座標の変換。GBufferのPassでは前フレームの座標も一緒に求めるので、この2つを組で使う |
| `TransformLocalNormalToWorld(normal)` | 法線の変換。軸ごとに違う拡縮と、負の拡縮にも対応する |
| `OffsetPreviousWorld(offset)` | 頂点をワールド空間で変形したときに、前フレームの変形量を渡す |

### 入口の生成

Unity風の4点マクロやVSへの`SV_InstanceID`手書きを不要とするため、利用者のVSとPSを、エンジンが生成した入口（`_HestiaVertexMain`・`_HestiaPixelMain`）で包む。

```hlsl
struct _HestiaVertexOutput
{
    _HestiaVaryings engine;
    <VSの戻り値の型> user;
};

_HestiaVertexOutput _HestiaVertexMain(<VSの引数>, uint _hestiaID : SV_InstanceID)
{
    __hestia.instanceID = _hestiaID;
    _HestiaVertexOutput output;
    output.user = VSMain(<VSの引数>);
    output.engine = __hestia;
    return output;
}

float4 _HestiaPixelMain(_HestiaVertexOutput input) : SV_Target0
{
    __hestia = input.engine;
    return PSMain(input.user);
}
```

- 利用者の頂点出力の構造体は書き換えず、`_HestiaVertexOutput`の中へそのまま入れる。エンジンの値を先頭に置くので、PSが引数を取らないときも、両方のStageで並びが揃う。
- 生成した入口は利用者のHLSLの後ろに足す。関数の引数へID受け渡しを差し込む方式は、モーションベクターのように渡す値が増えるたびに差し込む箇所が増えるため、使わない。
- **制約**：入口の関数の定義は、Passのソース（`.matsh`の`HLSL_BEGIN`または`SHARED_HLSL`内）に直接書く。`#include`先やマクロ展開で作った定義は見つけられず、読み込みエラーになる。PSの引数は、なしか頂点出力1つだけとする。
- **非インスタンス自動判別**：`Sky`等のようにVS / PSともに`Instances`を参照しないシェーダーは、DXC Reflectionに`Instances`バインディングが出ないことをもって`UsesInstances() == false`と自動判別する。

**検討メモ（決定ではない）**：Unityのような完全マクロ方式への移行も検討の余地がある。懸念は、PSでインスタンスデータを使うときに手書きのマクロが「インスタンシングを設定したシェーダー」のように見え、全3Dが自動でインスタンシングされる設計と食い違って見えることである。移行する場合も「全3Dが自動でインスタンシングされる」性質は保つ。

## `MaterialShader`の`InstanceLayout`とパッキング検証

`MaterialShader`のコンパイル時に、インスタンス構造体のレイアウトと既定値テンプレートを確定する。

```cpp
struct InstanceFieldDesc
{
    MaterialPropertyID id = 0;         // Material::MakePropertyID(name)
    std::string name;
    MaterialPropertyValue defaultValue;
    uint32_t offset = 0;               // 先頭64B(worldMatrix)の後ろを含む先頭からのバイトオフセット
    uint32_t size = 0;                 // StructuredBuffer規則上のバイト数
};

struct InstanceLayout
{
    uint32_t stride = 64;                   // 既定はworldMatrixのみの64B
    std::vector<InstanceFieldDesc> fields;  // カスタムフィールドのみ
    std::vector<std::byte> defaultTemplate; // stride分の既定値テンプレート（先頭64BはIdentity）
};
```

- `StructuredBuffer<T>`は`cbuffer`と異なり16バイト境界跨ぎパディングが入らない密パック規則（4バイトアライン：`bool` / `int32_t` / `float` = 4B、`Vector2` = 8B、`Vector3` = 12B、`Vector4` / `Color` = 16B、`Matrix3x3` = 36B、`Matrix4x4` = 64B、構造体全体は4バイト倍数）に従う。
- `CompileMaterialShader`がC++側で上記規則に沿って`offset`・`size`・`stride`を算出する。

## `InstancePropertyBlock`と`MeshRenderer`

- Engine内部の`InstancePropertyBlock`は、値の型を問わない`SetProperty(MaterialPropertyID, const MaterialPropertyValue&)`、`Remove(MaterialPropertyID)`、`Clear`、`IsEmpty`、`GetOverrides`だけを持つ。Engine内では値をそのまま渡せば`MaterialPropertyValue`へ暗黙に変換されるため、型別のSetterと名前（`std::string_view`）による`Remove`は持たない。
- 内部は`std::vector<InstancePropertyOverride>`（`MaterialPropertyID id`と`MaterialPropertyValue value`の組）で保持し、未設定のEntityは空のままヒープ確保ゼロとする。Shader非依存のID管理とすることで、Material / Shader差し替えやSubMeshごとに異なるShaderが割り当てられた場合でも整合性を保てる。
- Scriptに見える`HestiaGame::MeshRenderer`のFacadeは型別にし、`HestiaGame::Material`と同じ命名の`SetInstanceFloat`・`SetInstanceFloat3`・`SetInstanceColor`などと、`RemoveInstanceProperty`・`ClearInstanceProperties`を公開する。`MaterialPropertyValue`（variant）はScriptに見せず、DLL境界のテーブルの中だけでvariantを使う。
- `MeshRenderer`の`instanceColor`を廃止し、`InstancePropertyBlock instanceProperties;`へ一本化する（Static Entityへの設定・更新時は`StaticRenderSync::MarkDirty`を発火する）。

## `RenderWorld`接続と事前パック・バッチ記録

バッチ記録のホットループ内で`std::variant`型チェック・ID探索を行わず`memcpy`のみで完結させるため、非空オーバーライドを持つStaticは、`RenderWorld`への登録時に完成バイト列へ事前パックする。毎フレーム変わり得るDynamicは、可視のものだけを記録時にパックする。

### Dynamic・Staticそれぞれの保持とパック

- **Dynamic列**：上書き値を持つ物体だけが、受け渡し枠の`RenderObjects::properties`の自分の行へ書く（持たない物体は`MaterialList::hasProperties`を`false`にするだけ）。`CullFrustum`は可視のSubMeshのうち、カスタムフィールド持ちShaderのものだけ`RenderItem::overrides`へ渡し、`BindInstances`が`worldMatrix`＋既定値テンプレート＋オーバーライドを詰めて転送する。見えない物体の分を詰めないためで、事前パックはしない。
- **Static列**：上書き値を持つ登録だけが、`StaticItem::overrides`に上書き値と、SubMeshごとの完成バイト列（`InstanceCache`。パックしたときのShaderも覚える）を持つ。上書きのない登録は`nullptr`だけで済む。`UpsertStatic`時に1回だけパックし、EditorでShaderが差し替わったフレームだけ、Frame Setupの`RefreshStaticInstances`が、覚えたShaderと今のShaderが違うSubMeshを詰め直す。

### Passへの受け渡しと記録ループ

- 80バイトの`InstanceConstants`を廃止し、オブジェクト共通の変換は64バイトの`Matrix4x4_SIMD`だけにする。`RenderItem::world`が、受け渡し枠かStatic列の行列を指す。
- `RenderItem`は`const std::byte* packedInstance`（Staticの`cache.bytes.data()`）と`overrides`（Dynamicの上書き値）の一方を持つ。どちらも`CullFrustum`が設定し、参照先はフレームの記録が終わるまで変わらない。
- 記録（`DX12CommandRecorder`）は、バッチ先頭で`layout = item.shader->GetInstanceLayout()`と`stride = layout.stride`を1回取得し、以下の通り連続作業領域へ詰めて`UploadDrawData`後にRoot SRV `t0`（`InstancesSRV`）へバインドする。
  - `layout.fields.empty()`（通常シェーダー・64Bのみ）：分岐なしで`worldMatrix`を`memcpy`。
  - カスタムフィールドあり：`packedInstance`が非nullなら`memcpy` 1回、`overrides`があれば作業領域でパックしてから`memcpy`、どちらもなければ`defaultTemplate`を`memcpy`＋先頭64バイトへ`worldMatrix`を上書き。

## Root SignatureとUIの整理（`PerObjectCBV`廃止）

- [UIRenderPass.cpp](../../../Engine/Source/Graphics/UIRenderPass.cpp)の`ImageConstants`先頭64バイト（`world`）を`PerObjectCBV`（`b4`）ではなく`InstancesSRV`（`t0`）へバインドし、UI用シェーダーも`GetWorldMatrix()`を使用する。
- [DX12Pipelines.cpp](../../../Engine/Source/Graphics/DX12Pipelines.cpp)のRoot Signatureから`PerObjectCBV`（`b4`）を撤去する。利用者の定数バッファが`b4`を使うと、読み込みエラーにする。レジスタの一覧は[RenderPass](../RenderPass.md#カメラ定数と-shader-の接続)に定める。
- GBufferは、前フレームのWorld行列だけを`t1`の別のバッファで受け取る。`Instances`に混ぜないのは、使わないPassの1インスタンスを大きくしないため。
- `ForwardRenderPass` / `ShadowPass`の`if (IsInstancing())`分岐と、非インスタンス用の`PerObjectBuffer`定数更新経路を完全に撤去する（既存の`Unlit`・`DefaultPBR`・`UI`等の組み込みシェーダーも同契約へ揃える）。

## 検証と成立条件

- `BuildSolution.cmd`による全3構成（Editor / Development / Shipping x64）のビルドが通ること。
- 自動テストで`.matsh`の`[InstancedStruct]`構文（既定値・型制限・予約名`worldMatrix`エラー）、`StructuredBuffer`のオフセットとストライド、PSでの`FETCH_INSTANCE_DATA()`、`InstancePropertyBlock`設定・解除、Static / Dynamic事前パックおよびShader差し替え再パック、バッチ化描画（カスタムなし64B・カスタムあり既定値／上書き混在）を検証し全件通過すること。
- Editor・Game両構成で3D（PBR / Unlit / カスタム`[InstancedStruct]` / Shadow / Sky）・UI・ImGuiマルチビューポートが正常に描画され、D3D12 Debug Layerのエラー・警告が発生しないこと。

## 関連リンク

- [設計方針](../../DesignPrinciples.md)
- [全体設計](../../Architecture.md)
- [最低デバイス要件](../SystemRequirements.md)
- [レンダースレッド分離の設計](RenderThread.md)
- [Bindless移行の設計](Bindless.md)
- [RenderWorldとカリングの設計](RenderWorld.md)
- [MaterialShaderの設計](../MaterialShader.md)
- [RenderPass](../RenderPass.md)
- [Common.hlsl](../../../BuiltinAssets/Shaders/Common.hlsl)
- [DX12Pipelines](../../../Engine/Source/Graphics/DX12Pipelines.cpp)
- [MaterialShaderLoader](../../../Engine/Source/Asset/MaterialShaderLoader.cpp)
- [ShaderFile](../../../Engine/Source/Asset/ShaderFile.cpp)
- [MaterialShader](../../../Engine/Include/Asset/MaterialShader.h)
- [Material](../../../Engine/Include/Asset/Material.h)
- [MaterialPropertyValue](../../../Engine/Include/API/MaterialPropertyValue.h)
- [MeshRenderer](../../../Engine/Include/ECSComponents/Rendering/MeshRenderer.h)
- [UIRenderPass](../../../Engine/Source/Graphics/UIRenderPass.cpp)
