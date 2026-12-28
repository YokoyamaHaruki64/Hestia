# LightingShaderの設計

`.litsh`は、材質の値と光から色を求める計算（ShadingModel）を1つ定める。`.matsh`は`ShadingModel = 名前;`で使うモデルを選ぶ。

Lightingの位置づけは[Hybrid Rendering Pipeline](HybridPipeline.md#lighting)に定める。

## 書き方

```hlsl
LightingShader "Toon"
{
    Properties
    {
        _ToonEdgeSoftness ("Edge Softness", Range(0, 0.5)) = 0.02
    }

    HLSL_BEGIN
    #pragma direct ToonDirect

    float3 ToonDirect(SurfaceData surface, ViewData view, LightData light)
    {
        // 影の境目の位置は、.matshがcustomDataで渡す
        const float edge = surface.customData.x;
        const float amount = saturate(dot(surface.normal, light.direction)) * light.shadow;
        const float lit = smoothstep(edge - _ToonEdgeSoftness, edge + _ToonEdgeSoftness, amount);
        return surface.baseColor * light.color * lit;
    }
    HLSL_END
}
```

| `#pragma` | 関数の引数 | 渡される光 |
| --- | --- | --- |
| `direct` | `SurfaceData`、`ViewData`、`LightData` | 平行光 |
| `indirect_diffuse` | `SurfaceData`、`ViewData`、`float3 irradiance` | `IndirectDiffuse`の値。計算されていない画素は環境色 |
| `indirect_specular` | `SurfaceData`、`ViewData`、`float3 radiance` | `IndirectSpecular`の値と環境色を、映り込みの割合で混ぜたもの |

- 間接光は、`.litsh`が動く前に計算が終わっている。`.litsh`が決めるのは、届いた光を材質がどう受けるかだけとする。 [間接光のテクスチャ](HybridPipeline.md#間接光のテクスチャ)
- 書かなかった`#pragma`には、`PBR.hlsl`の標準の計算を使う。`PBR.hlsl`は書かなくても読み込まれる。上のToonは直接光だけを変え、間接光は標準のままになる。組み込みの`DefaultLit`は、どれも書かない`.litsh`とする。
- `ViewData`はワールド座標と視点への方向、`LightData`は光への方向、強さを掛けた色、影の可視度を持つ。影は色に掛けずに別に渡す。Toonのように、影も含めて境目を作る計算があるため。
- `irradiance`と`radiance`は、一様な環境色Lに囲まれているときにLになる単位で渡す。拡散光の標準の計算は`baseColor * (1 - metallic) * irradiance * occlusion`になる。
- `surface.occlusion`は、間接光の2つの関数の中で掛ける。
- Emissionはエンジンが足す。`.litsh`では足さない。
- CSで動くため、`Sample`や`ddx`のように微分を使う関数は書けない。テクスチャは`SampleLevel`で読む。
- エンジンがCSの入口を作り、GBufferの展開、IDの判定、`SceneColor`への書き込みを行う。

## ShadingModelのID

起動時に、組み込みとプロジェクトの`.litsh`をすべて読み込み、IDを`1`から割り当ててから`.matsh`を読む。IDはGBufferの8bitに入るので、最大255個とする。

IDは実行中だけの値で、ファイルには保存しない。`.matsh`は`LightingShader "名前"`の名前で参照する。名前の重複やコンパイルの失敗はErrorを記録し、そのファイルだけを使わない。IDは`DefaultLit`を`1`とし、残りはファイルのパスの順に付ける。組み込みの`DefaultLit`を読めないときと、上限の超過はFatalにする。`.litsh`は拡張子表に`LightingShader`型として登録する。

## Properties

Toonの境目のぼけのように、ShadingModel全体で1つの値を持つ。値の型と書き方は`.matsh`の`Properties`と同じ。

| 値 | 書く所 | 編集する所 |
| --- | --- | --- |
| Materialごと | `.matsh`の`Properties`から`customData`へ | Material Editor |
| ShadingModel全体 | `.litsh`の`Properties` | Lighting Window |

- 定数バッファは`b6`の`ShadingModelBuffer`に入れる。LightingのCSでもForwardのピクセルシェーダーでも、同じ番号で読む。
- 既定値は`.litsh`に、変更した値だけを`ProjectSettings/Lighting.yaml`に保存する。ゲーム全体の絵作りなので、Sceneごとには持たない。

```yaml
shadingModels:
  - shader: { guid: 1aab739d-1d62-4041-b04b-f208997c1df9 }
    properties:
      _ToonEdgeSoftness: 0.05
```

- ファイルがなければ、すべて既定値で動く。値の型と検証は[Materialの保存・読み込み](../Asset/MaterialSerialization.md)と同じ規則を使う。
- Editorなしの構成でも、起動時に同じファイルを読む。

### Lighting Window

登録されている`.litsh`を一覧し、選んだモデルの`Properties`を編集する。欄はMaterial Editorと同じ描画関数を使う。変更はすぐ画面に反映し、Undoに対応する。保存は、値の編集が確定したときに行う。

## Forwardからの利用

ForwardのPassに`ShadingModel = Toon;`と書くと、コンパイラが`.litsh`の本文を`.matsh`の本文に取り込む。ピクセルシェーダーから共通の関数を呼ぶと、同じ計算を使える。

```hlsl
float4 PSMain(VertexOutput input) : SV_Target0
{
    SurfaceData surface = CreateSurfaceData();
    ...
    return float4(EvaluateForwardLighting(surface, input.worldPosition), _BaseColor.a);
}
```

- 直接光、影、環境色による間接光、Emissionを足した色を返す。間接光のテクスチャは使わない。
- `.matsh`と`.litsh`の本文が1つになるので、同じ名前の関数や`Properties`があるとぶつかる。取り込む`.litsh`は自分で選んだ1つなので、名前を分けるのは書く人が行う。エンジンは両方のファイル名を出して読み込みエラーにするだけとし、名前空間で包む処理は入れない。`.litsh`の名前に`_ToonEdgeSoftness`のようにモデル名を付けておけば、まずぶつからない。
- GBufferで描くMaterialと、`.litsh`どうしではぶつからない。別のシェーダーとしてコンパイルする。

## 確認すること

- `#pragma`を1つだけ書いた`.litsh`で、残りが標準の計算になる。
- 同じ`.litsh`で、GBufferとForwardの直接光と影が一致する。
- Lighting Windowの変更が両ビューへすぐ反映され、保存と再起動の後も残る。
- 存在しない名前、名前の衝突で、原因のファイル名がログに出る。

## 関連

- [Hybrid Rendering Pipeline](HybridPipeline.md)
- [MaterialShader](../MaterialShader.md)
- [Material Editor](../Editor/MaterialEditor.md)
- [AssetメタデータとMetaTool](../Asset/MetaTool.md)
