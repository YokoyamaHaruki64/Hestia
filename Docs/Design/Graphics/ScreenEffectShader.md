# ScreenEffectShaderとVolumeの設計

`.scrsh`は、画面全体にかける効果を1つ定める。ToneMapとBloomも、同じ書き方の組み込みの`.scrsh`とする。どの効果をどの順番で、どんな値で使うかは、SceneやPrefabに置く`Volume`が持つ。

2026-12-24に採用した設計で、まだ実装していない。画面全体の処理の順番は[Hybrid Rendering Pipeline](HybridPipeline.md#passの順番)に定める。

## 書き方

`.matsh`と同じ`Pass`を並べ、上から順に実行する。`.matsh`にないのは、途中のテクスチャの宣言`Textures`と、Passの`Input`・`Output`、`#pragma screen`だけとする。

```hlsl
ScreenEffectShader "Bloom"
{
    Properties
    {
        _Threshold ("Threshold", Float) = 1.0
        _Intensity ("Intensity", Range(0, 1)) = 0.2
        _Scatter ("Scatter", Range(0, 1)) = 0.7
    }

    Textures
    {
        Down1 (1/2, RGBA16Float)
        Down2 (1/4, RGBA16Float)
        Up1 (1/2, RGBA16Float)
    }

    SHARED_HLSL_BEGIN
    #include "../Screen.hlsl"

    float4 Prefilter(float2 uv, Texture2D source) { ... }
    float4 Downsample(float2 uv, Texture2D source) { ... }
    float4 Composite(float2 uv, Texture2D scene, Texture2D bloom) { ... }

    float4 Upsample(float2 uv, Texture2D high, Texture2D low)
    {
        return float4(lerp(SampleScreen(high, uv).rgb, SampleScreen(low, uv).rgb, _Scatter), 1.0f);
    }
    SHARED_HLSL_END

    Pass "Prefilter"
    {
        Input = SceneColor;
        Output = Down1;
        HLSL_BEGIN
        #pragma screen Prefilter
        HLSL_END
    }

    Pass "Downsample"
    {
        Input = Down1;
        Output = Down2;
        HLSL_BEGIN
        #pragma screen Downsample
        HLSL_END
    }

    Pass "Upsample"
    {
        Input = Down1, Down2;
        Output = Up1;
        HLSL_BEGIN
        #pragma screen Upsample
        HLSL_END
    }

    Pass "Composite"
    {
        Input = SceneColor, Up1;
        Output = SceneColor;
        HLSL_BEGIN
        #pragma screen Composite
        HLSL_END
    }
}
```

| 項目 | 規則 |
| --- | --- |
| `Textures` | 途中のテクスチャの名前、画面に対する大きさ、形式。形式は`RGBA16Float`、`R11G11B10Float`、`RGBA8`、`R16Float` |
| `Input` | 読むテクスチャ。書いた順に、関数の`float2 uv`の後の引数へ渡す。最大7枚 |
| `Output` | 書くテクスチャ。1つだけ |
| `#pragma screen` | `float2 uv`と`Input`を受け取り、`float4`を返す関数 |
| `Properties` | `.matsh`と同じ型。`Texture2D`（LUTなど）も使える。`b3`に入る |

- エンジンがCSの入口を作り、`Output`のUAVへの書き込みと、バリアを受け持つ。`Input`と`Output`の番号は`b5`で渡す。
- 関数は受け取ったテクスチャの名前を知らないので、同じ`Downsample`を何段でも使える。
- 引数の数が`Input`と合わないときは、HLSLのコンパイルエラーになる。
- 名前はファイルごとに重ならないものを付ける。重なったら、後から読んだ方をErrorにして使わない。
- 共通の関数は`SHARED_HLSL_BEGIN`、そのPassだけの関数は`HLSL_BEGIN`に書く。

`Screen.hlsl`は次の関数を持つ。CSでは`Sample`を使えないので、代わりにこれを使う。

| 関数 | 用途 |
| --- | --- |
| `SampleScreen(texture, uv)` | 線形補間で読む |
| `SampleScreenPoint(texture, uv)` | 補間せずに読む。深度は、隣と混ぜると物の境目に存在しない距離ができるため、これで読む |
| `SampleNormal(texture, uv)` | `SceneNormal`を読み、ワールド法線に復元する。補間しない |
| `GetTexelSize(texture)` | 1画素の大きさ |

`Screen.hlsl`は`GBuffer.hlsl`を読み込むので、深度からワールド座標を求める`GetWorldPosition`も使える。Lightingと同じ関数を使い、`.scrsh`用に別の式を持たない。 [共通HLSL](HybridPipeline.md#共通hlsl)

### エンジンが用意する名前

| 名前 | 読む | 書く | 中身 |
| --- | --- | --- | --- |
| `SceneColor` | ○ | ○ | HDRの画面。1つ前の効果までかかった色 |
| `FinalColor` | ○ | ○ | ToneMapの後の画面。値はリニアで読み書きし、sRGBへの変換とアルファの1はエンジンが書く |
| `SceneDepth` | ○ | | 深度 |
| `SceneNormal` | ○ | | ワールド法線。圧縮された値なので、`SampleNormal`で読む |
| `MotionVector` | ○ | | 画面上の動き。段階6から |

- `SceneColor`と`FinalColor`は、同じPassの`Input`と`Output`の両方に書ける。別の画像へ書いて入れ替える処理はエンジンが行う。 [同じ名前を読んで書くPass](RenderGraph.md#同じ名前を読んで書くpass)
- 1つの`.scrsh`がエンジンの名前に書くのは、最後のPassの1回だけとする。

次の場合は読み込みエラーにする。

- 宣言していない名前を使った。まだ書いていない途中のテクスチャを読んだ。
- 最後のPassの`Output`が、`SceneColor`でも`FinalColor`でもない。途中のPassが、そのどちらかに書いた。
- `SceneColor`に書く効果が、まだできていない`FinalColor`を読んだ。

効果どうしでテクスチャを受け渡すこと、途中のPassを繰り返す構文は持たない。Bloomは5段を10個のPassで書く。

## 実行される場所

**入る場所は`Output`だけで決まる。**実行位置を指定する構文は持たない。

| `Output` | 入る場所 |
| --- | --- |
| `SceneColor` | ToneMapの直前（HDR） |
| `FinalColor` | ToneMapの直後（SDR） |

同じ場所の中の順番は、Volumeの一覧の並び順とする。DoFとBloomのように、どちらが先でも成り立ち、見た目の好みで決まるため。

ToneMapは、エンジンが組み込みの`ToneMap`を必ず1回実行する。一覧には出さず、値だけを変えられる。`SceneColor`を読んで`FinalColor`に書く効果を作ると、ToneMapの後に実行されて結果を上書きするので、自作のToneMapへの差し替えになる。

効果を足すときにC++は変わらない。`.scrsh`を書き、Volumeの一覧へ足すだけで動く。

## Volume

`Volume`は、間接光とポストプロセスの設定をまとめたComponentで、SceneとPrefabに保存する。

```
Volume
├─ Priority         0
├─ Lighting         Ambient    SSGI    SSR
├─ HDR              1. DoF     2. Bloom
├─ Tone Map         Exposure
└─ SDR              1. FXAA
```

| 項目 | 内容 |
| --- | --- |
| `priority` | 有効なVolumeの中で、値が一番大きい1つだけを使う。同じ値なら、最初に処理したもの |
| `ambient` | 環境色。`HDRColor` |
| `ssgi`、`ssr` | ON/OFF。それぞれ段階8、7から |
| `hdr`、`sdr` | 効果の一覧。効果ごとに、`.scrsh`の参照、ON/OFF、`Properties`の値 |
| `toneMap` | `ToneMap`の`Properties`の値 |

- 使うVolumeの設定を丸ごと使い、ほかのVolumeとは混ぜない。
- Volumeがなければ、既定の環境色と既定のToneMapだけで描く。SSGIとSSRはOFFになる。
- 1つのVolumeに、同じ効果は1回しか入れられない。Scriptが名前で効果を指すため。
- SceneビューにもGameと同じVolumeを使う。
- `VolumeProcess`が`PreRender`で1つを選び、設定を値で写して`GraphicsSystem`へ渡す。Graphicsは、受け取った並び順のとおりにPassを足すだけで、ComponentとInspectorを知らない。
- PSOは`.scrsh`を読み込んだときに作り、途中のテクスチャは一覧に入った時点でOFFでも作る。演出の途中で初めてONにしたときに引っかからないようにするため。

### Inspector

- `HDR`と`SDR`を別の一覧で表示し、追加、削除、ON/OFF、ドラッグでの並べ替えができる。追加した効果は`Output`を見て正しい方の一覧の末尾に入れる。一覧をまたぐ移動はできない。
- 効果の値の欄は`.scrsh`の`Properties`から作る。Material Editorと同じ描画関数を使う。
- 変更は、ほかのComponentと同じくUndoと保存の対象になる。

### 保存

```yaml
Volume:
  priority: 0
  ambient: [0.08, 0.08, 0.08, 1, 0]
  ssgi: true
  ssr: true
  hdr:
    - shader: { guid: 1aab739d-1d62-4041-b04b-f208997c1df9 }
      enabled: true
      properties:
        _Intensity: 0.4
  toneMap:
    _Exposure: 0.5
  sdr: []
```

- `properties`は既定値と違う値だけを保存する。型は`.scrsh`の宣言から決め、変換と検証は[Materialの保存・読み込み](../Asset/MaterialSerialization.md)と同じ規則を使う。
- 今の`SerializedValue`は、名前付きの値の組を持てない。Volumeのために、名前と値の組の列を足す。 [Componentのシリアライズ](../Serialize/ComponentSerialization.md#メモリ上の保存データ)
- `.scrsh`を解決できない効果は、ログを出してその効果だけを外す。

### Scriptからの操作

1つのVolumeを置き、値をScriptで動かすのを基本の使い方とする。

```cpp
// 必殺技の間だけ、Bloomを強くして画面を明るくする
volume.SetFloat("Bloom", "_Intensity", Lerp(0.2f, 0.9f, t));
volume.SetExposure(Lerp(0.0f, 0.5f, t));

volume.SetEffectEnabled("DoF", true);
```

- 効果は`ScreenEffectShader "名前"`の名前で指す。値の操作は`Material`と同じく型別の関数（`SetFloat`、`SetColor`など）にする。
- 変えられるのは、値とON/OFFだけとする。一覧への追加と並べ替えはEditorで行い、演出で使う効果はOFFで入れておく。
- 高い`priority`のVolumeを有効にすれば、設定をまとめて切り替えられる。

### 範囲を持つVolume

初版のVolumeは画面全体に効く。範囲だけを入れると、境目をまたいだ瞬間に画面が切り替わるので、範囲と混ぜる幅は同時に入れる。

入れるときも別のComponentにせず、`Volume`に形（既定は全体）と混ぜる幅を足す。効果の一覧と順番は、全体に効くVolumeのうち`priority`が一番大きいものに従い、範囲を持つVolumeからは、同じ効果の値だけを混ぜる。

## 組み込みの効果

| 名前 | 内容 |
| --- | --- |
| `ToneMap` | 露出を掛け、Khronos PBR Neutralで0～1に収める。`_Exposure`は段数で、既定は0 |
| `Bloom` | 明るい部分を取り出し、5段の縮小と拡大で広げて足す。`_Threshold`、`_Intensity`、`_Scatter` |

Bloomの取り出しでは、入力に上限を掛け、明るいほど重みを下げて平均する。1画素だけ極端に明るい点が、画面全体へ広がったり、ちらついたりするのを防ぐため。

## 確認すること

- 構文のエラーごとに、ファイル名、Pass名、テクスチャ名がログに出る。
- 効果の並べ替え、ON/OFF、値の変更が、GameとSceneの両方に反映される。
- SceneとPrefabへの保存と復元で、並び順と値が一致する。
- Scriptで値を変えたとき、次の描画から反映される。
- Volumeがない、1つ、`priority`の違う2つの場合に、使われる設定が正しい。

## 関連

- [Hybrid Rendering Pipeline](HybridPipeline.md)
- [RenderGraph](RenderGraph.md)
- [MaterialShader](../MaterialShader.md)
- [Process単位のInspector](../Editor/Inspector.md)
- [Game向けAsset Facade](../Asset/AssetFacade.md)
