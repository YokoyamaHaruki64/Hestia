# Hybrid Rendering Pipelineの設計

不透明な物の材質をGBufferへ書き、光の計算をCompute Shader（CS）でまとめて行う。半透明と空、特殊な描画はForwardで描く。色はToneMapの直前までHDRで扱う。

| 文書 | 定めること |
| --- | --- |
| この文書 | Passの順番、GBuffer、`.matsh`のSurface、Lighting、Forward、モーションベクター、SSR・SSGI、色 |
| [RenderPass](../RenderPass.md) | `IRenderPass`の契約、カリングから記録までの流れ |
| [RenderGraph](RenderGraph.md) | Passの並べ方、バリア、名前で共有するテクスチャ、前フレームの画像 |
| [LightingShader](LightingShader.md) | `.litsh`の構文、ShadingModel、Lighting Window |
| [ScreenEffectShader](ScreenEffectShader.md) | `.scrsh`の構文、Volume、組み込みの効果 |

## Passの順番

ビューごとに、次の順で実行する。

| Pass | 種類 | 読む | 書く |
| --- | --- | --- | --- |
| Shadow | ラスタライズ | | `ShadowMap` |
| GBuffer | ラスタライズ | | GBuffer、`MotionVector`、`SceneDepth` |
| 間接光を書く効果（SSGI、SSR） | CS（`.scrsh`） | GBuffer、`SceneDepth`、`MotionVector`、`PreviousSceneColor` | `IndirectDiffuse`、`IndirectSpecular` |
| Lighting | CS | GBuffer、`SceneDepth`、`ShadowMap`、`IndirectDiffuse`、`IndirectSpecular` | `SceneColor` |
| Forward | ラスタライズ | `ShadowMap` | `SceneColor`、`SceneDepth` |
| HDRの効果（Bloomなど） | CS（`.scrsh`） | `SceneColor`など | `SceneColor` |
| ToneMap | CS（`.scrsh`） | `SceneColor` | `FinalColor` |
| SDRの効果（FXAAなど） | CS（`.scrsh`） | `FinalColor`など | `FinalColor` |
| UI | ラスタライズ | | `FinalColor` |

- エンジンのPassの順番は、`RenderPipeline`にコードで書く。`.scrsh`は、書くテクスチャから入る場所が決まり、同じ場所の中の順番はVolumeが決める。 [Passの並び](RenderGraph.md#passの並び)
- SSR・SSGIのための処理は、エンジンのC++には持たない。ほかの効果と同じ`.scrsh`で、間接光のテクスチャへ書くだけになる。
- 影のないビューでは、Shadowを並びに入れない。

## GBuffer

| テクスチャ | 形式 | 中身 |
| --- | --- | --- |
| `GBuffer0` | `RGBA8_UNORM_SRGB` | RGBにBaseColor、AにOcclusion |
| `GBuffer1` | `RG16_UNORM` | ワールド法線（Octahedralで2成分に圧縮） |
| `GBuffer2` | `RGBA8_UNORM` | Roughness、Metallic、`customData`×2 |
| `GBuffer3` | `R11G11B10_FLOAT` | Emission |
| `MaterialMetadata` | `R16_UINT` | 下位8bitにShadingModelのID、上位8bitにFlags |
| `MotionVector` | `RG16_FLOAT` | 今の画面座標から前フレームの画面座標への差（UV単位） |
| `SceneDepth` | `R24G8_TYPELESS` | DSVは`D24_UNORM_S8_UINT`、SRVは`R24_UNORM_X8_TYPELESS` |

- BaseColorはsRGB形式で保存する。リニアのまま8bitに入れると、暗い色の階調が足りず縞になるため。
- 法線は16bit×2にする。8bitだと、滑らかな面のハイライトとSSRの映り込みに段が出やすいため。
- ShadingModelのIDは、`0`が`None`（何も描かれていない画素を含む）、`1`以降が`.litsh`。割り当ては[LightingShader](LightingShader.md#shadingmodelのid)に定める。
- Flagsの最初のビットは`SSRReceive`（この面にSSRをかけるか）とする。
- Material IDとObject IDは持たない。Materialごとに値の並びが違い、IDがあってもLightingから値を引けない。物ごとの輪郭線やEditorでの選択、GPU Drivenで必要になったときに、使う処理と一緒に足す。GBufferへの詰め込みはエンジンが行うので、`.matsh`の書き直しは出ない。
- GBufferの5枚と`MotionVector`は、描く前に0でクリアする。`.scrsh`が法線を読むときに、何も描かれていない画素で前のフレームの値を拾わないようにするため。
- Stencilは使わず、将来のマスクのために空けておく。

### 画面用のテクスチャの容量

ビューごとに持ち、ビューの大きさが変わったら作り直す。1920×1080の1ビューで、SSR・SSGI・BloomをVolumeに入れたときの容量は、形式からの計算で次のとおり。Shadow Map（2048×2048×4枚で64MiB）は別に数える。

| テクスチャ | 容量 |
| --- | --- |
| GBufferの5枚 | 約36MiB |
| `MotionVector` | 約8MiB |
| `SceneDepth` | 約8MiB |
| `SceneColor`の3枚（今の画像、効果の書き込み先、前フレーム） | 約47MiB |
| `FinalColor` | 約8MiB |
| `IndirectSpecular` | 約16MiB |
| `IndirectDiffuse`（半解像度） | 約4MiB |
| SSGIの途中（半解像度の3枚） | 約10MiB |
| Bloomの途中（5段） | 約5MiB |

全部で約142MiBになる。SDRの効果を入れると`FinalColor`がもう1枚、HDRの効果を2つ以上入れると`SceneColor`がもう1枚増える。

## `.matsh`のSurface

GBufferのPassは、色ではなく材質の値を返す関数を書く。

```hlsl
Pass "GBuffer"
{
    RenderType = GBuffer;
    ShadingModel = DefaultLit;

    HLSL_BEGIN
    #pragma vertex VSMain
    #pragma surface SurfaceMain

    SurfaceData SurfaceMain(VertexOutput input)
    {
        SurfaceData surface = CreateSurfaceData();
        surface.baseColor = _BaseMap.Sample(WrapLinearSampler, input.uv).rgb * _BaseColor.rgb;
        surface.normal = normalize(input.normal);
        surface.roughness = _Roughness;
        surface.metallic = _Metallic;
        surface.emission = _Emission.rgb;
        return surface;
    }
    HLSL_END
}
```

| `SurfaceData`の項目 | 型 | `CreateSurfaceData()`の値 |
| --- | --- | --- |
| `baseColor` | `float3` | 0.8 |
| `normal` | `float3` | `(0, 1, 0)`（上向き） |
| `roughness`、`metallic` | `float` | 0.5、0 |
| `occlusion` | `float` | 1（遮蔽なし） |
| `emission` | `float3` | 0 |
| `customData` | `float2` | 0。ShadingModelごとに自由に使う0～1の値 |

- GBufferへ詰めるピクセルシェーダーは、読み込みのときにエンジンが生成する。`.matsh`はGBufferの形式と枚数を知らない。
- `customData`は、Toonの影の境目の位置のように、Materialから`.litsh`へ画素ごとの値を渡すために使う。`.litsh`はMaterialの値を直接読めない。
- `SSRReceive = Off;`をPassに書くと、その面にSSRをかけない。省略すると`On`とする。

次の場合は読み込みエラーにする。

- GBufferのPassで`ShadingModel`を省略した。使わない場合も`None`と書く。書き忘れた面が光らない原因に気づけるようにするため。
- GBufferのPassの`RenderQueue`が`2500`より大きい、または`Blend`を指定した。
- `ShadingModel`に、存在しない`.litsh`の名前を書いた。
- GBufferのPassが、次の2つの関数を使っていない。

### 頂点座標の変換

頂点シェーダーは、2つの共通関数を組で使ってクリップ座標を求める。

```hlsl
const float4 worldPosition = TransformLocalToWorld(position);
output.position = TransformWorldToClip(worldPosition);
```

`TransformLocalToWorld`が前フレームのWorld行列でも座標を計算しておき、`TransformWorldToClip`が前フレームのクリップ座標を求める。前後のクリップ座標をピクセルシェーダーへ渡す入出力はエンジンが生成し、`.matsh`には書かない。

間でワールド座標を変形したとき（風揺れなど）は、前フレームの変形量を`OffsetPreviousWorld(offset)`で渡す。

2つの関数を使わないGBufferのPassを読み込みエラーにするのは、モーションベクターが間違った値になり、映り込みがずれるだけで原因に気づきにくいため。

### 出力先の種類

PSOの出力先の形式は`RenderType`から決まる。

| `RenderType` | 出力先 |
| --- | --- |
| `GBuffer` | GBufferの5枚と`MotionVector` |
| `ShadowCaster` | 深度だけ |
| `Forward` | `SceneColor`（`RGBA16_FLOAT`） |
| `UI` | `FinalColor`（`RGBA8_UNORM_SRGB`） |

## Lighting

Lightingは直接光と間接光を1つのCSで計算し、`SceneColor`へ書く。

```hlsl
surface.emission
    + Direct(surface, view, light)
    + IndirectDiffuse(surface, view, irradiance)
    + IndirectSpecular(surface, view, radiance)
```

- 間接光は、先に実行された`.scrsh`がテクスチャへ書いておく。Lightingは読むだけで、どの効果が書いたかを知らない。
- ShadingModelごとにCompute PSOを作り、画面全体へ1回ずつDispatchする。IDが違う画素はすぐ終わる。種類が増えてGPU時間が問題になったら、画面をタイルに分け、含まれるShadingModelだけを実行する形にする。
- `None`の画素には背景色を書き、Forwardがその上に描く。全画素をLightingが書くので、`SceneColor`はクリアしない。
- ワールド座標は`SceneDepth`と逆行列から求める。
- 影は`Shadow.hlsl`の`SampleDirectionalShadow`を使う。
- `SampleDirectionalShadow`は法線マップを適用する前の法線を受け取る契約だが、GBufferの法線は適用後の値になる。今の`DefaultPBR`は法線マップを使わないので差はない。法線マップを入れて影の縁が乱れたら、深度から面の法線を求める。

### 間接光のテクスチャ

| テクスチャ | 形式と大きさ | RGB | A |
| --- | --- | --- | --- |
| `IndirectDiffuse` | `RGBA16_FLOAT`、半解像度 | 面に届く拡散光 | ビュー空間の奥行き。0は値なし |
| `IndirectSpecular` | `RGBA16_FLOAT`、等倍 | 反射方向から届く光 | 反射光の割合。残りは環境色 |

- `IndirectDiffuse`は、奥行きの近い画素を優先して拡大する。物の境目で、隣の面の光がにじまないようにするため。
- 書く効果がない、またはOFFなら、アルファ0の黒が読めるので、環境色だけになる。ON/OFFを伝える値はいらない。
- テクスチャに書くのは入ってくる光で、材質との掛け算は`.litsh`の`indirect_diffuse`と`indirect_specular`が行う。間接光の求め方と、それをどう受けるかを、別々に差し替えられる。

## Forward

Forwardは、不透明、背景、半透明の順に`SceneColor`へ描く。描く順番と背景の規則は[RenderPass](../RenderPass.md#forwardrenderpass)と[SkyDome](../SkyDome.md)に定める。

- 間接光は二重にかからない。Lightingが光を計算するのはGBufferの画素だけで、Forwardの物は自分のピクセルシェーダーの中で光の計算を終える。
- ForwardのPassにも`ShadingModel`を書くと、`.litsh`の計算を再利用できる。間接光は環境色だけを使い、SSRとSSGIは受けない。 [Forwardからの利用](LightingShader.md#forwardからの利用)

**不透明な物をForwardで描くときは、`ShadingModel = None`のGBufferのPassも持たせる。**深度とモーションベクターを書くためで、持たせないと、SSRの中でその物が後ろの面に貼り付いたように映る。検出はしない。

```hlsl
Pass "GBuffer" { RenderType = GBuffer; ShadingModel = None; ... }
Pass "Forward" { ... }
```

2つのPassの頂点座標は完全に一致させる。ずれると、自分が書いた深度に負けて表面がちらつく。どちらも`TransformLocalToWorld`と`TransformWorldToClip`を使えば一致する。

## 前フレームのWorld行列とモーションベクター

前フレームのWorld行列はレンダースレッドの`RenderWorld`が、`renderId`を添字にした専用の配列`m_previousMatrices`で持つ。ECSと、受け渡し枠の`RenderObjects`には足さない。

1. 記録では、今の行列を受け渡し枠から、前フレームの行列を`m_previousMatrices`から読む。
2. 全ビューの記録が終わったら、`StorePreviousMatrices`が枠の行列を`m_previousMatrices`へコピーする。

| 対象 | 前フレームの行列 |
| --- | --- |
| 動いていないDynamic | 毎フレームコピーするので、今と同じ値になる |
| Static | 配列を持たず、今の行列を使う |
| 空の行 | コピーのときに無効の印を付ける。次に現れたフレームは今の行列を使う |

- 返却された`renderId`は、空の行を1フレーム渡してから再利用する。同じフレームで別の物が使うと、前の物の行列を前フレームの値として読んでしまうため。
- コピーは6000行で約384KB。計測して重ければ範囲に分けて並列にする。
- GPUへは`_HestiaPreviousWorlds`（`t1`）として、GBufferのPassだけに渡す。`Instances`（`t0`）は`[InstancedStruct]`で利用者が形を決めるバッファなので混ぜない。
- `CameraBuffer`は、そのビューの前フレームのViewProjectionを持つ。
- スキニングを入れたら、前フレームの骨の行列も同じ方法で持つ。

## 前フレームの色

SSRとSSGIは、当たった点の色を前フレームの`SceneColor`（`PreviousSceneColor`）から読む。Forwardまで描いた後の、ポストプロセスをかける前の色を使う。かけた後の色だと、Bloomのにじみが反射に映り、次のフレームでさらににじむため。

```
今の深度で探索 → 当たった画素のMotionVectorを読む → 前フレームの位置の色を読む
```

- 探索と読み取りは`ScreenTrace.hlsl`の`TraceScreen`と`SamplePreviousColor`にまとめ、SSRとSSGIで共有する。
- 読むときは、NaNとInfを0にし、上限（64）を掛ける。1画素の異常値がフレームをまたいで広がるのを防ぐため。
- 直前のフレームでそのビューを描いていないとき、初回、リサイズの直後は、`hasPreviousFrame`が0になる。効果はこれを見て、環境色を使う。
- カメラの切り替えは検出しない。1フレームの乱れは許容する。
- 前フレームで別の物に隠れていた点は、手前の物の色を読む。初版では許容する。

画像の持ち方と切り替えは[RenderGraph](RenderGraph.md#前フレームの画像)に定める。

## SSR

[SSR.scrsh](../../../BuiltinAssets/Shaders/ScreenShaders/SSR.scrsh)が、画素ごとに反射方向へ1本のレイを飛ばし、`IndirectSpecular`へ書く。低Roughnessの面だけを対象にするので、ノイズがほぼ出ず、隣の画素の結果で均す必要がない。

アルファに書く反射光の割合は、次の3つから決める。Lightingは、残りを環境色で補う。

1. レイが何かに当たったか。
2. 前フレームの位置が画面の中か。端に近いほど下げる。
3. Roughnessが低いか。0.2から0.5にかけて環境色へ滑らかに切り替える。

- `SSRReceive`が立っていない面と、GBufferに描かれていない画素では探索しない。
- テクスチャへ書かずにLightingの中で計算する方が、メモリと帯域は少ない。それでも分けるのは、ほかの効果と同じ仕組みで足し引きでき、GPU時間も別に測れるため。
- ざらついた面のぼけた反射が必要になったら、結果を均すPassを`SSR.scrsh`に足す。Lightingと`.litsh`は変わらない。

## SSGI

[SSGI.scrsh](../../../BuiltinAssets/Shaders/ScreenShaders/SSGI.scrsh)が、3つのPassで`IndirectDiffuse`へ書く。レイを散らすのでノイズが出て、前フレームの結果と隣の画素で均す必要がある。すべて半解像度で行う。

| Pass | 処理 | 出力 |
| --- | --- | --- |
| `Trace` | 法線の周りへレイを飛ばし、前フレームの色を読む。外れたレイは環境色 | `SSGIRaw`（`R11G11B10_FLOAT`） |
| `Accumulate` | 前フレームの結果と混ぜる（時間方向の蓄積） | `SSGIHistory`（`RGBA16_FLOAT`。Aに奥行き） |
| `Blur` | 奥行きと法線を見て、境目を越えないようにぼかす | `IndirectDiffuse` |

- 蓄積は、`MotionVector`で前の位置を求めて`PreviousSSGIHistory`を読む。保存した奥行きと大きく違うとき、画面の外、前フレームがないときは捨て、今の結果だけを使う。動いた敵の後ろから現れた床に残像を出さないため。
- レイの本数（1画素2本）、探索の回数（16回）、混ぜる割合（0.95）、奥行きの許容差（5%）は、シェーダーの定数で持つ。GPU時間と見た目で決める値で、Sceneごとに変えるものではないため、`Properties`には出さない。

## 環境色

SSRとSSGIが当たらなかったとき、OFFのとき、Forwardの間接光には、一様な環境色`ambientColor`を使う。[Volume](ScreenEffectShader.md#volume)の`Ambient`（`HDRColor`）で設定し、Volumeがなければ既定値のリニア`0.08`とする。

空のテクスチャから環境光を作るようになったら、この色を置き換える。

## 色の扱い

**エンジンの中の色はすべてリニアで持つ。**sRGBになるのは、Inspectorのピッカー、色のテクスチャのファイル、画面への出力だけとする。

| 範囲 | 値 |
| --- | --- |
| BaseColor、Roughness、Metallicなど材質の値 | 0～1 |
| 光の強さ、Emission、`SceneColor`、間接光 | 0以上で上限なし |
| ToneMapの後とUI | 0～1 |

### `Color`と`HDRColor`

```cpp
// 光る色。GPUへはrgbに2^intensityを掛けた値を渡す
struct HDRColor
{
    Color color;
    float intensity = 0.0f;
};
```

- `Color`は`Color::FromSRGB(...)`と`ToSRGB()`を持つ。アルファは変換しない。コードと`.matsh`の既定値、`.material`に書く数値はリニアとする。
- Inspectorの色の欄は、表示のときに`ToSRGB`で変換し、**編集されたときだけ**`FromSRGB`で書き戻す。ImGuiは渡した値をそのまま画面の色として扱い、変換しない。編集していないときにも書き戻すと、往復の誤差で値が少しずつ変わる。
- `HDRColor`の`intensity`は段数で、0で等倍、1上げるごとに2倍になる。アルファには掛けない。`.matsh`では`_Emission ("Emission", HDRColor) = (1, 1, 1, 1, 0)`、保存は`[r, g, b, a, intensity]`、HLSLからは掛けた後の`float4`に見える。色と強さを別々に保存するので、強さを変えても選んだ色はずれない。
- Scriptからは、Materialの`SetHDRColor`と、MeshRendererの`SetInstanceHDRColor`で設定する。
- `DirectionalLight`は`color`と`intensity`を別に持つ。こちらの`intensity`はそのまま掛ける倍率で、0なら消灯になる。

### テクスチャと画面出力

- 色空間の情報がないPNGは、sRGBとして読む。法線やRoughnessなどのデータ用のテクスチャは、`.meta`の`colorSpace`で`linear`を指定する。 [AssetメタデータとMetaTool](../Asset/MetaTool.md)
- `FinalColor`は`RGBA8_TYPELESS`で作り、CSからは`UNORM`のUAVとして、UIからは`UNORM_SRGB`のRTVとして書く。CSで書くときのsRGBへの変換は、`.scrsh`からエンジンが生成する入口が行う。
- EditorのGameとSceneの表示は、`RGBA8_UNORM`のSRVで値をそのまま読む。資源の形式は`TYPELESS`なので、SRVの形式を明示する。
- ToneMapはKhronos PBR Neutralとする。約0.8までの色をほぼ変えず、それより明るい部分だけを圧縮する。露出は`_Exposure`で手動とし、自動露出は持たない。

## シェーダーのレジスタとRoot Signature

描画とComputeで、同じRoot Signatureを使う。割り当ての一覧は[RenderPass](../RenderPass.md#カメラ定数と-shader-の接続)に定める。

- `b3`には、`.matsh`ではMaterialの値、`.scrsh`ではその効果の`Properties`を入れる。
- `b5`の8個の定数には、UIの画像の番号、またはCSの書き込み先のUAVの番号を入れる。
- 影の比較サンプラー（`s5`）は、ピクセルシェーダーとCSの両方から使う。

## 共通HLSL

複数の種類のシェーダーが使う関数を、次のファイルに分けて置く。

| ファイル | 中身 | 使う所 |
| --- | --- | --- |
| `Core.hlsl` | 時刻、カメラ、サンプラー、番号からテクスチャを得る関数、画面用のテクスチャの名前 | 下のすべて |
| `Common.hlsl` | `TransformLocalToWorld`など、物体ごとのデータ（`Instances`）を使う関数 | `.matsh` |
| `GBuffer.hlsl` | `SurfaceData`、GBufferへの詰め込みと展開、法線の圧縮と復元、`SampleNormal`、`GetWorldPosition`、`GetViewDepth` | GBuffer、Lighting、`.litsh`、`.scrsh` |
| `Screen.hlsl` | `SampleScreen`など、画面のテクスチャを読む関数。`GBuffer.hlsl`も読み込む | `.scrsh`、Lighting |
| `ScreenTrace.hlsl` | 深度の探索と、前フレームの色の読み取り | SSR、SSGI |
| `Shadow.hlsl` | 影の判定 | Lighting、Forward |
| `PBR.hlsl` | 標準の光の計算 | Lighting、`.litsh` |
| `Lighting.hlsl` | `.litsh`の関数と標準の計算をつなぐ。`EvaluateForwardLighting` | 生成するHLSLだけ |
| `LightingPass.hlsl` | LightingのCSの入口。間接光を読んで補う | 生成するHLSLだけ |

- **法線の圧縮と復元は`GBuffer.hlsl`だけに置く。**書く側と読む側で式がずれると、光の向きが少しだけ狂い、気づきにくいため。
- 圧縮した法線は、隣の画素と混ぜると違う向きになる。`SampleNormal`は補間せずに読んで復元する。
- `.matsh`は`Common.hlsl`だけを読み込めばよい。

## メモリ帯域の見積もり

1920×1080の1ビューで、GPUメモリを読み書きする量を、テクスチャの形式とPassの構成から計算した。**実測ではない。**圧縮の効果を入れず、Materialのテクスチャと頂点の読み込みも含めていない。ぼかしや影の比較のように近くの画素を何度も読む処理は、キャッシュに乗るものとして1回分だけを数えた。大きい所と桁を知るために使う。

| Pass | 1画素あたり | 1フレーム | 前提 |
| --- | --- | --- | --- |
| Shadow | — | 134MB | 2048×2048×4枚の全面を1回、深度の読み書き8B |
| GBuffer | 45B | 93MB | 書き込み22B、深度8B、重なり1.5回 |
| SSGI | 53B | 110MB | 半解像度、レイ2本、各16回の探索。蓄積とぼかしを含む |
| SSR | 78B | 161MB | 画面の3割が対象、48回の探索 |
| Lighting | 58B | 120MB | ShadingModelは2種類、影は1画素16B |
| Forward | 26B | 54MB | 空が2割、半透明が画面1枚分 |
| Bloom | 31B | 64MB | 5段 |
| ToneMap、SDRの効果1つ、UI、BackBufferへのコピー | 30B | 63MB | UIは画面の3割 |
| 合計 | — | 約800MB | |

| 構成 | 60FPS | 120FPS |
| --- | --- | --- |
| すべて | 約48GB/s | 約96GB/s |
| SSRとSSGIなし | 約30GB/s | 約61GB/s |

- EditorでGameとSceneを両方表示すると、およそ2倍になる。
- 大きいのはSSR、Shadow、Lighting、SSGIの順。GBufferを1枚（4B）減らしても、書き込みと読み込みを合わせて全体の3%ほどしか変わらない。
- 探索の1回は、SSGIではレイ1本で1画素あたり1B、SSRの対象の画素では4Bになる。SSRとSSGIの量は、回数にほぼ比例する。
- 減らすときは、SSRの探索の回数と対象にするRoughness、Shadow Mapの解像度とカスケードごとの更新頻度、SSGIのレイの本数の順に見る。
- 実際に帯域が足りないかは、PassごとのGPU時間とPIXなどの計測で判断する。

## 初版で扱わないもの

- Async Compute。GPU時間が足りないときに検討する。
- SSAO。作るときは、`AmbientOcclusion`の名前をエンジンに足し、Lightingが読む。書く側は、SSRと同じく`.scrsh`にする。
- 点光源、自動露出、空からの環境光、ざらついた面のSSR。
- `.matsh`から深度や画面の色を読むこと。Forwardを不透明と半透明に分ける必要がある。

## 関連

- [RenderPass](../RenderPass.md)
- [MaterialShader](../MaterialShader.md)
- [Directional LightとShadow Map](../ShadowMap.md)
- [SkyDome](../SkyDome.md)
- [並列描画](ParallelRender.md)
- [RenderWorldとカリング](RenderWorld.md)
- [Bindless](Bindless.md)
