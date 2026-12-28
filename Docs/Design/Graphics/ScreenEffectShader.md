# ScreenEffectShaderとVolumeの設計

`.scrsh`は、画面のテクスチャを読んで別のテクスチャを書く効果を1つ定める。Bloom、ToneMap、SSR、SSGIのどれも、同じ書き方の組み込みの`.scrsh`になっている。どの効果をどの順番で、どんな値で使うかは、SceneやPrefabに置く`Volume`が持つ。

画面全体の処理の順番は[Hybrid Rendering Pipeline](HybridPipeline.md#passの順番)、テクスチャの管理は[RenderGraph](RenderGraph.md)に定める。

## 書き方

`.matsh`と同じ`Pass`を並べ、上から順に実行する。`.matsh`にないのは、テクスチャの宣言`Textures`と、Passの`Input`・`Output`、`#pragma screen`だけとする。

```hlsl
ScreenEffectShader "SimpleBloom"
{
    Properties
    {
        _Threshold ("Threshold", Range(0, 10)) = 1.0
        _Intensity ("Intensity", Range(0, 1)) = 0.2
    }

    Textures
    {
        SimpleBloomHalf (1/2, R11G11B10Float)
        SimpleBloomQuarter (1/4, R11G11B10Float)
    }

    SHARED_HLSL_BEGIN
    float4 Prefilter(float2 uv, Texture2D source) { ... }
    float4 Downsample(float2 uv, Texture2D source) { ... }

    float4 Composite(float2 uv, Texture2D scene, Texture2D bloom)
    {
        return float4(SampleScreenPoint(scene, uv).rgb + SampleScreen(bloom, uv).rgb * _Intensity, 1.0f);
    }
    SHARED_HLSL_END

    Pass "Prefilter"
    {
        Input = SceneColor;
        Output = SimpleBloomHalf;
        HLSL_BEGIN
        #pragma screen Prefilter
        HLSL_END
    }

    Pass "Downsample"
    {
        Input = SimpleBloomHalf;
        Output = SimpleBloomQuarter;
        HLSL_BEGIN
        #pragma screen Downsample
        HLSL_END
    }

    Pass "Composite"
    {
        Input = SceneColor, SimpleBloomQuarter;
        Output = SceneColor;
        HLSL_BEGIN
        #pragma screen Composite
        HLSL_END
    }
}
```

| 項目 | 規則 |
| --- | --- |
| `Textures` | 新しく作るテクスチャの名前、画面に対する大きさ（`1`か`1/N`）、形式。形式は`RGBA16Float`、`R11G11B10Float`、`RGBA8`、`R16Float` |
| `Input` | 読むテクスチャ。書いた順に、関数の`float2 uv`の後の引数へ渡す。省略できる |
| `Output` | 書くテクスチャ。8つまで。大きさはすべて同じにする |
| `#pragma screen` | 画素ごとに呼ぶ関数。`Output`が1つなら`float4`を返す |
| `Properties` | `.matsh`と同じ型。`Texture2D`（LUTなど）も使える。`b3`に入る |

- エンジンがCSの入口を作り、`Output`への書き込みとバリアを受け持つ。
- 関数は受け取ったテクスチャの名前を知らないので、同じ`Downsample`を何段でも使える。エンジンの名前は、引数で受け取らず、`SceneDepth`のように直接書いて読むこともできる。そのときも`Input`には書く。書かないと黒が読める。
- 引数の数が`Input`と合わないときは、HLSLのコンパイルエラーになる。
- 共通の関数は`SHARED_HLSL_BEGIN`、そのPassだけの関数は`HLSL_BEGIN`に書く。

`Output`が2つ以上のときは、戻り値の代わりに`out`引数で返す。引数は`Input`の後に、`Output`の順で並べる。

```hlsl
void Split(float2 uv, Texture2D scene, out float4 bright, out float4 dark)
```

`Screen.hlsl`は書かなくても読み込まれ、次の関数を使える。CSでは`Sample`を使えないので、代わりにこれを使う。

| 関数 | 用途 |
| --- | --- |
| `SampleScreen(texture, uv)` | 線形補間で読む |
| `SampleScreenPoint(texture, uv)` | 補間せずに読む。深度は、隣と混ぜると物の境目に存在しない距離ができるため、これで読む |
| `SampleNormal(texture, uv)` | `GBuffer1`を読み、ワールド法線に復元する。補間しない |
| `GetTexelSize(texture)` | 1画素の大きさ |
| `GetWorldPosition(uv, depth)`、`GetViewDepth(depth)` | 深度から、ワールド座標とカメラからの奥行きを求める |

深度の中でレイを進める効果は、`ScreenTrace.hlsl`を読み込む。 [共通HLSL](HybridPipeline.md#共通hlsl)

### エンジンが用意する名前

| 名前 | 書けるか | 中身 |
| --- | --- | --- |
| `SceneColor` | ○ | HDRの画面。1つ前の効果までかかった色 |
| `FinalColor` | ○ | ToneMapの後の画面。値はリニアで読み書きし、sRGBへの変換とアルファの1はエンジンが書く |
| `IndirectDiffuse`、`IndirectSpecular` | ○ | Lightingが使う間接光。中身は[間接光のテクスチャ](HybridPipeline.md#間接光のテクスチャ)に定める |
| `GBuffer0`～`GBuffer3`、`MaterialMetadata`、`MotionVector` | ○ | 材質と動き。中身は[GBuffer](HybridPipeline.md#gbuffer)に定める |
| `SceneDepth`、`ShadowMap` | | 深度 |
| `Previous`＋名前 | | その名前の、前フレームの画像。`SceneColor`にも、自分で宣言した名前にも使える |

- 同じ名前を、同じPassの`Input`と`Output`の両方に書ける。別の画像へ書いて指す先を替える処理は、エンジンが行う。 [同じ名前を読んで書くPass](RenderGraph.md#同じ名前を読んで書くpass)
- 途中のPassも、エンジンの名前へ書ける。
- テクスチャの名前は、すべての`.scrsh`で共有する。別の効果が宣言した名前も`Input`に書ける。ほかとぶつからないよう、名前の先頭に効果の名前を付ける。

### 読み込みエラー

- `Output`がない、9つ以上ある、同じ名前が2回ある、大きさがそろっていない。
- `Output`に、書けない名前か、宣言していない名前を書いた。
- `Textures`で、エンジンかほかの`.scrsh`が使っている名前、`Previous`で始まる名前、知らない形式を宣言した。
- `ScreenEffectShader "名前"`が、別の`.scrsh`と重なった。後から読んだ方を使わない。

`Input`の名前は、読み込みでは確かめない。別の`.scrsh`が後から宣言するかもしれないためで、書くPassがないまま実行されると、ログにErrorが1回出る。 [書かれていない名前を読むPass](RenderGraph.md#書かれていない名前を読むpass)

Passを繰り返す構文は持たない。Bloomは5段を10個のPassで書く。

## 実行される場所

**入る場所は、読み書きするテクスチャだけで決まる。**実行位置を指定する構文は持たない。

| 読み書きするもの | 入る場所 | Volumeの一覧 |
| --- | --- | --- |
| Lightingが読む名前（`IndirectDiffuse`など）へ書く | Lightingの直前 | `HDR` |
| `FinalColor`を読むか書く | ToneMapの後 | `SDR` |
| それ以外 | Forwardの後、ToneMapの前 | `HDR` |

- 効果は、中のPassをまとめて1か所に入れる。1つでもLightingが読む名前へ書くPassがあれば、全体がLightingの前になる。
- 同じ場所の中の順番は、Volumeの一覧の並び順とする。DoFとBloomのように、どちらが先でも成り立ち、見た目の好みで決まるため。
- ToneMapは、エンジンが組み込みの`ToneMap`を必ず1回実行する。一覧には出さず、値だけを変えられる。`SceneColor`を読んで`FinalColor`に書く効果を`SDR`に入れると、ToneMapの結果を上書きするので、自作のToneMapへの差し替えになる。

効果を足すときにC++は変わらない。`.scrsh`を書き、Volumeの一覧へ足すだけで動く。

## Volume

`Volume`は、環境色と画面の効果の設定をまとめたComponentで、SceneとPrefabに保存する。

```
Volume
├─ Priority         0
├─ Lighting         Ambient
├─ HDR              1. SSGI    2. SSR    3. Bloom
├─ Tone Map         Exposure
└─ SDR              1. FXAA
```

| 項目 | 内容 |
| --- | --- |
| `priority` | 有効なVolumeの中で、値が一番大きい1つだけを使う。同じ値なら、最初に処理したもの |
| `ambient` | 環境色。`HDRColor` |
| `hdr`、`sdr` | 効果の一覧。効果ごとに、`.scrsh`の参照、ON/OFF、`Properties`の値 |
| `toneMap` | `ToneMap`の`Properties`の値 |

- 使うVolumeの設定を丸ごと使い、ほかのVolumeとは混ぜない。
- Volumeがなければ、既定の環境色と既定のToneMapだけで描く。SSGIとSSRもかからない。
- 1つのVolumeに、同じ効果は1回しか入れられない。Scriptが名前で効果を指すため。
- SceneビューにもGameと同じVolumeを使う。
- `VolumeProcess`が`PreRender`で1つを選び、設定を値で写して`GraphicsSystem`へ渡す。Graphicsは、受け取った並び順のとおりにPassを足すだけで、ComponentとInspectorを知らない。
- PSOは`.scrsh`を読み込んだときに作り、テクスチャは一覧に入った時点でOFFでも作る。演出の途中で初めてONにしたときに引っかからないようにするため。

### Inspector

- `HDR`と`SDR`を別の一覧で表示し、追加、削除、ON/OFF、ドラッグでの並べ替えができる。`Add Effect`には、その一覧に入れられる効果だけが出る。一覧をまたぐ移動はできない。
- 効果の値の欄は`.scrsh`の`Properties`から作る。Material Editorと同じ描画関数`DrawPropertyValues`を使う。
- 変更は、ほかのComponentと同じくUndoと保存の対象になる。

### 保存

```yaml
Volume:
  priority: 0
  ambient: [0.08, 0.08, 0.08, 1, 0]
  hdr:
    - shader: { guid: 889fe8eb-9e26-41c5-bd0f-d03c540a4fe5 }
      enabled: true
      properties:
        _Intensity: 0.4
  toneMap:
    _Exposure: 0.5
  sdr: []
```

- `properties`は既定値と違う値だけを保存する。型は`.scrsh`の宣言から決め、変換と検証は[Materialの保存・読み込み](../Asset/MaterialSerialization.md)と同じ`PropertyValues`が行う。
- `.scrsh`を解決できない効果と、入れる一覧の違う効果は、ログを出してその効果だけを外す。使えない値は、その値だけを既定値にする。

### Scriptからの操作

1つのVolumeを置き、値をScriptで動かすのを基本の使い方とする。

```cpp
// 必殺技の間だけ、Bloomを強くして画面を明るくする
volume.SetFloat("Bloom", "_Intensity", Lerp(0.2f, 0.9f, t));
volume.SetExposure(Lerp(0.0f, 0.5f, t));

volume.SetEffectEnabled("SSR", false);
```

- 効果は`ScreenEffectShader "名前"`の名前で指す。値の操作は`Material`と同じく型別の関数（`SetFloat`、`SetColor`など）にする。
- 変えられるのは、`priority`、`ambient`、効果の値とON/OFFだけとする。一覧への追加と並べ替えはEditorで行い、演出で使う効果はOFFで入れておく。
- 高い`priority`のVolumeを有効にすれば、設定をまとめて切り替えられる。使うテクスチャが違うVolumeへ替えたフレームは、作り直しで描画が一瞬止まる。止めたくない演出では、両方のVolumeに同じ効果を入れておく。 [作成と破棄](RenderGraph.md#作成と破棄)

### 範囲を持つVolume

初版のVolumeは画面全体に効く。範囲だけを入れると、境目をまたいだ瞬間に画面が切り替わるので、範囲と混ぜる幅は同時に入れる。

入れるときも別のComponentにせず、`Volume`に形（既定は全体）と混ぜる幅を足す。効果の一覧と順番は、全体に効くVolumeのうち`priority`が一番大きいものに従い、範囲を持つVolumeからは、同じ効果の値だけを混ぜる。

## 組み込みの効果

| 名前 | 内容 |
| --- | --- |
| `ToneMap` | 露出を掛け、Khronos PBR Neutralで0～1に収める。`_Exposure`は段数で、既定は0 |
| `Bloom` | 明るい部分を取り出し、5段の縮小と拡大で広げて足す。`_Threshold`、`_Intensity`、`_Scatter` |
| `SSR` | 滑らかな面へ、画面に映っているものを反射させる。 [SSR](HybridPipeline.md#ssr) |
| `SSGI` | 周りの面で跳ね返った拡散光を集める。 [SSGI](HybridPipeline.md#ssgi) |

Bloomの取り出しでは、入力に上限を掛け、明るいほど重みを下げて平均する。1画素だけ極端に明るい点が、画面全体へ広がったり、ちらついたりするのを防ぐため。

## 確認すること

- 構文のエラーごとに、ファイル名、行番号かPass名、原因の名前がログに出る。
- 効果の並べ替え、ON/OFF、値の変更が、GameとSceneの両方に反映される。
- SceneとPrefabへの保存と復元で、並び順と値が一致する。
- Scriptで値を変えたとき、次の描画から反映される。
- Volumeがない、1つ、`priority`の違う2つの場合に、使われる設定が正しい。

`.scrsh`の読み込みとVolumeの保存を確かめる自動テストは、まだない。

## 関連

- [Hybrid Rendering Pipeline](HybridPipeline.md)
- [RenderGraph](RenderGraph.md)
- [MaterialShader](../MaterialShader.md)
- [Process単位のInspector](../Editor/Inspector.md)
- [Game向けAsset Facade](../Asset/AssetFacade.md)
