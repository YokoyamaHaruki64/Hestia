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

- **既定値**：`Properties`と同形式（例：`float4 color = (1, 1, 1, 1);`、省略時はゼロ初期化）を指定できる。パーサで既定値とフィールド順を読み取り、HLSL出力時には`= ...`を除去する。
- **対応型**：`MaterialPropertyValue`の数値系に対応するHLSL組み込み型（`bool`・`int`・`float`・`float2`・`float3`・`float4`・`float3x3`・`float4x4`）のみとする。
- **予約フィールド名**：先頭にエンジンが自動挿入する`worldMatrix`をユーザーが自前で宣言した場合はパーサでエラーとする。
- **省略時**：`[InstancedStruct]`を省略したシェーダーでは、コンパイラが固定名`_HestiaInstanceData`で`worldMatrix`のみの構造体を自動生成する。

### コンパイラ自動挿入（`SHARED_HLSL`直前）

コンパイラが生成するのは構造体定義・バッファ宣言・ID変数のみとし、取得用マクロやヘルパ関数は`Common.hlsl`側へ分離する。

```hlsl
struct <StructName>
{
    row_major float4x4 worldMatrix;
    /* カスタムフィールド（省略時はなし） */
};
StructuredBuffer<<StructName>> Instances : register(t0);
static uint __hestia_instanceID;
```

### `Common.hlsl`の取得マクロ・ヘルパ関数

旧`PerObjectBuffer`（`b4`）および裸のグローバル名`world`を撤去し、座標変換とインスタンス参照を[Common.hlsl](../../../BuiltinAssets/Shaders/Common.hlsl)へ集約する。

```hlsl
#define FETCH_INSTANCE_DATA() (Instances[__hestia_instanceID])

float4x4 GetWorldMatrix()
{
    return Instances[__hestia_instanceID].worldMatrix;
}

float4 TransformLocalToWorld(float3 localPosition)
{
    return mul(float4(localPosition, 1.0f), GetWorldMatrix());
}

float3 TransformLocalNormalToWorld(float3 localNormal)
{
    const float4x4 m = GetWorldMatrix();
    const float3 axisX = m[0].xyz;
    const float3 axisY = m[1].xyz;
    const float3 axisZ = m[2].xyz;
    const float3 adjX = cross(axisY, axisZ);
    const float3x3 cofactors = float3x3(adjX, cross(axisZ, axisX), cross(axisX, axisY));
    const float orientation = dot(axisX, adjX) < 0.0f ? -1.0f : 1.0f;
    return mul(localNormal, cofactors) * orientation;
}
```

### VS / PSへの引数自動差し込みと使用判定

Unity風の4点マクロやVSへの`SV_InstanceID`手書きを不要とするため、Passコンパイル時にエントリ関数の引数と`{`直後へID受け渡しを自動差し込みする（改行を増やさず同一行へ挿入し、DXCのエラー行番号を維持する）。

1. **PS先行コンパイル**：`#pragma pixel`対象関数の定義に`, nointerpolation uint __hestia_in_id : HESTIA_INSTANCE_ID`と`{ __hestia_instanceID = __hestia_in_id;`を挿入してコンパイルする。
2. **PS使用判定**：PSのDXC Reflectionに`HESTIA_INSTANCE_ID`入力が残ったか（PS内で`GetWorldMatrix()`や`FETCH_INSTANCE_DATA()`等を参照したか）を確認する。
3. **VSコンパイル**：`#pragma vertex`対象関数の定義に`SV_InstanceID`（自前宣言がなければ`, uint __hestia_sv_id : SV_InstanceID`）と`__hestia_instanceID = __hestia_sv_id;`を挿入する。手順2でPSが使用していた場合のみ、VSへ`, out nointerpolation uint __hestia_out_id : HESTIA_INSTANCE_ID`と`__hestia_out_id = __hestia_sv_id;`を追加し、PSで使わないPassや`ShadowCaster`では余分な出力を出さない。
4. **制約**：`#pragma vertex` / `#pragma pixel`対象のエントリ関数定義は、Passのソース（`.matsh`の`HLSL_BEGIN`または`SHARED_HLSL`内）に直接記述すること。`#include`先、マクロ展開、`#if`による分岐で定義を作ってはならない。差し込みは字句だけで定義を1つに決めるため、決められない書き方は黙って誤らずにエラーで止める（同名の定義が複数ある場合はエラー）。
5. **非インスタンス自動判別**：`Sky`等のようにVS / PSともに`Instances`を参照しないシェーダーは、DXC Reflectionに`Instances`バインディングが出ないことをもって`UsesInstances() == false`と自動判別する。

エントリ関数を包むラッパー関数を生成する方式は、PSへIDを渡すためにVSの出力構造体を書き換える必要があり、字句の解析が減らないため採らない。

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
- `DXMaterialShaderCompiler`はC++側で上記規則に沿って`offset`・`size`・`stride`を算出し、コンパイル時にDXC Reflectionが返す`Instances`のストライド（`D3D12_SHADER_INPUT_BIND_DESC::NumSamples`＝`StructuredBuffer`の`ByteStride`）と`stride`の一致を検証する。

## `InstancePropertyBlock`と`MeshRenderer`

- Engine内部の`InstancePropertyBlock`は、値の型を問わない`SetProperty(MaterialPropertyID, const MaterialPropertyValue&)`、`Remove(MaterialPropertyID)`、`Clear`、`IsEmpty`、`GetOverrides`だけを持つ。Engine内では値をそのまま渡せば`MaterialPropertyValue`へ暗黙に変換されるため、型別のSetterと名前（`std::string_view`）による`Remove`は持たない。
- 内部は`std::vector<InstancePropertyOverride>`（`MaterialPropertyID id`と`MaterialPropertyValue value`の組）で保持し、未設定のEntityは空のままヒープ確保ゼロとする。Shader非依存のID管理とすることで、Material / Shader差し替えやSubMeshごとに異なるShaderが割り当てられた場合でも整合性を保てる。
- Scriptに見える`HestiaGame::MeshRenderer`のFacadeは型別にし、`HestiaGame::Material`と同じ命名の`SetInstanceFloat`・`SetInstanceFloat3`・`SetInstanceColor`などと、`RemoveInstanceProperty`・`ClearInstanceProperties`を公開する。`MaterialPropertyValue`（variant）はScriptに見せず、DLL境界のテーブルの中だけでvariantを使う。
- `MeshRenderer`の`instanceColor`を廃止し、`InstancePropertyBlock instanceProperties;`へ一本化する（Static Entityへの設定・更新時は`StaticRenderSync::MarkDirty`を発火する）。

## `RenderWorld`接続と事前パック・バッチ記録

バッチ記録のホットループ内で`std::variant`型チェック・ID探索を行わず`memcpy`のみで完結させるため、非空オーバーライドを持つEntityのみ`RenderWorld`側の登録・フレーム展開段階で完成バイト列へ事前パックする。

### Dynamic・Staticそれぞれの保持とパック

- **Dynamic列**：`DynamicRenderSubmission`へ`overrideOffset` / `overrideCount`を、提出区画（`DynamicSubmissionBuffer`）へ共有フラット配列`overrides`を持たせる（`InstancePropertyBlock`が空のEntityは`overrideCount = 0`で何も積まない）。`RenderWorld`は`m_dynamicMaterials[slot]`と同じ添字`slot`を持つ並列配列`m_dynamicPackedOffsets[slot]`（未パックは`UINT32_MAX`）と共有フラット`m_dynamicPackedBytes`を保持し、フレーム開始時の`PushDynamic`で非空Entity×カスタムフィールド持ちShaderのSubMesh分だけ`worldMatrix`＋既定値テンプレート＋オーバーライド適用済み`stride`バイトを1回パックする。
- **Static列**：SparseSetの各`denseIndex`に`m_staticOverrides[s]`と`m_staticSubMeshCaches[s][subMeshIndex]`（`{ const MaterialShader* shader; std::vector<std::byte> bytes; }`、空Entityは空配列で0バイト）を保持し、`UpsertStatic`時に1回だけパックする。`MaterialShader`はロード後不変のため、`CollectVisible`時に`cache.shader == currentShader`のポインタ比較1回で有効性を検証し、EditorでのShader差し替え時のみ再パックする。

### Passへの受け渡しと記録ループ

- 80バイトの`InstanceConstants`を廃止し、オブジェクト共通の変換配列は64バイトの`Matrix4x4_SIMD`配列（`m_worldMatrices`）へスリム化する。
- `RenderItem`へ`const std::byte* packedInstance = nullptr;`を追加し、`CollectVisible`でStaticの`cache.bytes.data()`またはDynamicの`m_dynamicPackedBytes.data() + byteOffset`を設定する（`PushDynamic` / `UpsertStatic`後の`CollectVisible`〜`Record`区間では再確保が起きないため、ポインタはフレーム完了まで有効）。
- `ForwardRenderPass` / `ShadowPass`はバッチ先頭で`layout = item.shader->GetInstanceLayout()`と`stride = layout.stride`を1回取得し、以下の通り連続作業領域へ詰めて`UploadDrawData`後にRoot SRV `t0`（`InstancesSRV`）へバインドする。
  - `layout.fields.empty()`（通常シェーダー・64Bのみ）：分岐なしで`worldMatrix`を`memcpy`。
  - カスタムフィールドあり：`cmdItem.packedInstance`が非nullなら`memcpy` 1回、nullなら`defaultTemplate`を`memcpy`＋先頭64バイトへ`worldMatrix`を上書き。

## Root SignatureとUIの整理（`PerObjectCBV`廃止）

- [UIRenderPass.cpp](../../../Engine/Source/Graphics/UIRenderPass.cpp)の`ImageConstants`先頭64バイト（`world`）を`PerObjectCBV`（`b4`）ではなく`InstancesSRV`（`t0`）へバインドし、UI用シェーダーも`GetWorldMatrix()`を使用する。
- [DX12Pipelines.cpp](../../../Engine/Source/Graphics/DX12Pipelines.cpp)のRoot Signatureから`PerObjectCBV`（`b4`）を撤去し、計6パラメータ（`b0` `PerFrameCBV`、`b1` `CameraCBV`、`b2` `LightCBV`、`b3` `PerMaterialCBV`、`b5` `DrawConstants`、`t0` `InstancesSRV`、計14 DWORDs）へ整理する。
- `ForwardRenderPass` / `ShadowPass`の`if (IsInstancing())`分岐と、非インスタンス用の`PerObjectBuffer`定数更新経路を完全に撤去する（既存の`Unlit`・`DefaultPBR`・`UI`等の組み込みシェーダーも同契約へ揃える）。

## 検証と成立条件

- `BuildSolution.cmd`による全3構成（Editor / Development / Shipping x64）のビルドが通ること。
- 自動テストで`.matsh`の`[InstancedStruct]`構文（既定値・型制限・予約名`worldMatrix`エラー）、`StructuredBuffer`オフセット／ストライドとDXC Reflection照合、PS使用時のみの`HESTIA_INSTANCE_ID`自動転送、`InstancePropertyBlock`設定・解除、Static / Dynamic事前パックおよびShader差し替え再パック、バッチ化描画（カスタムなし64B・カスタムあり既定値／上書き混在）を検証し全件通過すること。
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
- [DXMaterialShaderCompiler](../../../Engine/Source/Graphics/DXMaterialShaderCompiler.cpp)
- [MaterialShaderParser](../../../Engine/Source/Asset/MaterialShaderParser.cpp)
- [MaterialShader](../../../Engine/Include/Asset/MaterialShader.h)
- [Material](../../../Engine/Include/Asset/Material.h)
- [MaterialPropertyValue](../../../Engine/Include/API/MaterialPropertyValue.h)
- [MeshRenderer](../../../Engine/Include/ECSComponents/Rendering/MeshRenderer.h)
- [UIRenderPass](../../../Engine/Source/Graphics/UIRenderPass.cpp)
