# Hybrid Rendering Pipelineの設計

不透明な物の材質をGBufferへ書き、光の計算をCompute Shader（CS）でまとめて行う。半透明と空、特殊な描画はForwardで描く。色はToneMapの直前までHDRで扱う。

2026-12-24に採用した設計で、まだ実装していない。現在の描画は[RenderPass](../RenderPass.md)のForwardだけの構成で、[段階](#実装の段階)に沿って置き換える。

| 文書 | 定めること |
| --- | --- |
| この文書 | Passの順番、GBuffer、`.matsh`のSurface、Lighting、Forward、モーションベクター、SSR・SSGI、色、段階 |
| [RenderGraph](RenderGraph.md) | Passの登録、バリア、ビューごとのテクスチャの表、前フレームの画像 |
| [LightingShader](LightingShader.md) | `.litsh`の構文、ShadingModel、Lighting Window |
| [ScreenEffectShader](ScreenEffectShader.md) | `.scrsh`の構文、Volume、ToneMapとBloom |

## Passの順番

ビューごとに、次の順で実行する。順番はC++に固定で書き、設定やファイルからは変えられない。

| Pass | 種類 | 読む | 書く |
| --- | --- | --- | --- |
| GBuffer | ラスタライズ | | GBuffer、`MotionVector`、`SceneDepth` |
| Shadow | ラスタライズ | | `ShadowMap` |
| SSGI | CS | GBuffer、`SceneDepth`、`MotionVector`、`PreviousSceneColor`、`PreviousSSGI` | `SSGI`、`SSGIBlurred` |
| Lighting | CS | GBuffer、`SceneDepth`、`ShadowMap`、`SSGIBlurred`、`MotionVector`、`PreviousSceneColor` | `SceneColor` |
| Forward | ラスタライズ | `ShadowMap` | `SceneColor`、`SceneDepth` |
| HDRの効果（Bloomなど） | CS | `SceneColor`など | `SceneColor` |
| ToneMap | CS | `SceneColor` | `FinalColor` |
| SDRの効果（FXAAなど） | CS | `FinalColor`など | `FinalColor` |
| UI | ラスタライズ | | `FinalColor` |

- 影が必要になるのはLightingからなので、ShadowをGBufferの後、SSGIの前に置く。将来SSGIをAsync Computeへ移すときに、Shadowと重ねられる。
- ラスタライズもCSも`IRenderPass`として、ジョブで記録する。連続するCSのPassは1つのジョブにまとめる。 [ジョブの分け方](RenderGraph.md#ジョブの分け方)
- 有効でない処理のPassは、並びに足さない。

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

すべてビューごとに持ち、ビューの大きさが変わったら作り直す。1920×1080の1ビューの容量は、形式からの計算で次のとおり。Shadow Mapは別に数える。

| テクスチャ | 容量 | 持つ段階 |
| --- | --- | --- |
| GBufferの5枚 | 約36MiB | 2 |
| `SceneDepth` | 約8MiB | 1 |
| `SceneColor`、`FinalColor` | 約24MiB | 1 |
| `PreviousSceneColor`（ポストプロセスの書き込み先を兼ねる） | 約16MiB | 5 |
| ポストプロセス用のHDRの3枚目、SDRの2枚目 | 約24MiB | 5 |
| Bloomの途中（5段） | 約11MiB | 5 |
| `MotionVector` | 約8MiB | 6 |
| SSGI（半解像度の4枚） | 約12MiB | 8 |

全部で約137MiBになる。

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

- GBufferへ詰めるピクセルシェーダーはコンパイラが生成する。`.matsh`はGBufferの形式と枚数を知らない。
- `customData`は、Toonの影の境目の位置のように、Materialから`.litsh`へ画素ごとの値を渡すために使う。`.litsh`はMaterialの値を直接読めない。
- `SSRReceive = Off;`をPassに書くと、その面にSSRをかけない。省略すると`On`とする。

次の場合は読み込みエラーにする。

- GBufferのPassで`ShadingModel`を省略した。使わない場合も`None`と書く。
- GBufferのPassの`RenderQueue`が`2500`より大きい、または`Blend`を指定した。
- `ShadingModel`に、存在しない`.litsh`の名前を書いた。

### 頂点座標の変換

頂点シェーダーは、2つの共通関数を組で使ってクリップ座標を求める。

```hlsl
const float4 worldPosition = TransformLocalToWorld(position);
output.position = TransformWorldToClip(worldPosition);
```

`TransformLocalToWorld`が前フレームのWorld行列でも座標を計算しておき、`TransformWorldToClip`が前フレームのクリップ座標を求める。間でワールド座標を変形した場合（風揺れなど）は、同じ量を前フレームの座標にも足す。前後のクリップ座標を頂点シェーダーの出力とピクセルシェーダーの入力へ足すのはコンパイラで、`.matsh`には書かない。

この2関数を通らないGBufferのPassは、段階6から読み込みエラーにする。通らないとモーションベクターが間違った値になり、映り込みがずれるだけで原因に気づきにくいため。

### 出力先の種類

PSOの出力先の形式は`RenderType`から決まる。UIはToneMapの後の`FinalColor`へ描くので、`RenderType = UI`を足し、組み込みのUIのシェーダーを`Forward`から移す。

| `RenderType` | 出力先 |
| --- | --- |
| `GBuffer` | GBufferの5枚、段階6から`MotionVector` |
| `ShadowCaster` | 深度だけ |
| `Forward` | `SceneColor`（`RGBA16_FLOAT`） |
| `UI` | `FinalColor`（`RGBA8_UNORM_SRGB`） |

## Lighting

Lightingは直接光と間接光を1つのCSで計算し、`SceneColor`へ書く。

```hlsl
float3 result = surface.emission;
result += Direct(surface, view, light);
result += IndirectDiffuse(surface, view, irradiance);     // SSGIか環境色
result += IndirectSpecular(surface, view, radiance);      // SSRか環境色
```

- ShadingModelごとにCompute PSOを作り、画面全体へ1回ずつDispatchする。IDが違う画素はすぐ終わる。種類が増えてGPU時間が問題になったら、画面をタイルに分け、含まれるShadingModelだけを実行する形にする。
- `None`の画素にはCameraの背景色を書き、Forwardがその上に描く。全画素をLightingが書くので、段階3からは`SceneColor`のクリアが要らない。
- ワールド座標は`SceneDepth`と逆行列から求める。
- 影は`Shadow.hlsl`の`SampleDirectionalShadow`を使う。Shadow Mapは、ピクセルシェーダーとCSの両方から読める状態にする。
- `SampleDirectionalShadow`は法線マップを適用する前の法線を受け取る契約だが、GBufferの法線は適用後の値になる。今の`DefaultPBR`は法線マップを使わないので差はない。法線マップを入れて影の縁が乱れたら、深度から面の法線を求める。

## Forward

Forwardは、不透明、背景、半透明の順に`SceneColor`へ描く。描く順番と背景の規則は[RenderPass](../RenderPass.md#forwardrenderpass)と[SkyDome](../SkyDome.md)のまま変えない。

- 間接光は二重にかからない。Lightingが書くのはGBufferの画素だけで、Forwardの物は自分のピクセルシェーダーの中で光の計算を終える。
- ForwardのPassにも`ShadingModel`を書くと、`.litsh`の計算を再利用できる。間接光は環境色だけを使い、SSRとSSGIは受けない。 [Forwardからの利用](LightingShader.md#forwardからの利用)

**不透明な物をForwardで描くときは、`ShadingModel = None`のGBufferのPassも持たせる。**深度とモーションベクターを書くためで、持たせないと、SSRの中でその物が後ろの面に貼り付いたように映る。検出はしない。

```hlsl
Pass "GBuffer" { RenderType = GBuffer; ShadingModel = None; ... }
Pass "Forward" { ... }
```

2つのPassの頂点座標は完全に一致させる。ずれると、自分が書いた深度に負けて表面がちらつく。どちらも`TransformLocalToWorld`と`TransformWorldToClip`を使えば一致する。

## 前フレームのWorld行列とモーションベクター

前フレームのWorld行列はレンダースレッドの`RenderWorld`が、`renderId`を添字にした専用の配列`m_previousMatrices`で持つ。ECSと`RenderObjects`は変えない。

1. 記録では、今の行列を受け渡し枠から、前フレームの行列を`m_previousMatrices`から読む。
2. 全ビューの記録が終わったら、枠の行列を`m_previousMatrices`へコピーする。

| 対象 | 前フレームの行列 |
| --- | --- |
| 動いていないDynamic | 毎フレームコピーするので、今と同じ値になる |
| Static | 配列を持たず、今の行列を使う |
| 空の行 | コピーのときに無効の印を付ける。次に現れたフレームは今の行列を使う |

- 返却された`renderId`は、1フレーム遅らせて再利用する。同じフレームで別の物が使うと空の行になる瞬間がなく、前の物の行列を読んでしまうため。
- コピーは6000行で約384KB。計測して重ければ範囲に分けて並列にする。
- GPUへは`PreviousWorlds`（`t1`）として、GBufferのPassだけに渡す。`Instances`（`t0`）は`[InstancedStruct]`で利用者が形を決めるバッファなので混ぜない。
- `CameraBuffer`に、そのビューの前フレームのViewProjectionを足す。
- スキニングを入れたら、前フレームの骨の行列も同じ方法で持つ。

## 前フレームの色

SSRとSSGIは、当たった点の色を前フレームの`SceneColor`（`PreviousSceneColor`）から読む。Forwardまで描いた後の、ポストプロセスをかける前の色を使う。かけた後の色だと、Bloomのにじみが反射に映り、次のフレームでさらににじむため。

```
今の深度で探索 → 当たった画素のMotionVectorを読む → 前フレームの位置の色を読む
```

- 読むときは、NaNとInfを0にし、上限を掛ける。1画素の異常値がフレームをまたいで広がるのを防ぐため。
- 直前のフレームでそのビューを描いていないとき、初回、リサイズの直後は無効とし、環境色を使う。
- カメラの切り替えは検出しない。1フレームの乱れは許容する。
- 前フレームで別の物に隠れていた点は、手前の物の色を読む。初版では許容する。
- `SceneColor`のアルファは誰も読まない。

画像の持ち方と切り替えは[RenderGraph](RenderGraph.md#前フレームの画像)に定める。

## SSR

テクスチャへは書かず、LightingのCSの中で反射方向へ1本のレイを飛ばす。初版は低Roughnessの面だけを対象にするので、ノイズがほぼ出ず、隣の画素の結果で均す必要がないため。

```hlsl
const float4 reflection = TraceSSR(surface, view);    // rgb：反射光、a：信頼度
const float3 radiance = lerp(ambientColor, reflection.rgb, reflection.a);
```

信頼度は次の3つから決める。

1. レイが何かに当たったか。
2. 前フレームの位置が画面の中か。端に近いほど下げる。
3. Roughnessが低いか。上がるほど環境色へ滑らかに切り替える。

- Volumeの`SSR`がOFFのとき、または`SSRReceive`が立っていない面では探索しない。
- SSRだけのGPU時間は測れない。ON/OFFしたときのLightingの差で見る。
- ざらついた面のぼけた反射が必要になったら、`TraceSSR`を別のPassへ移し、結果をテクスチャに書く。`.litsh`は`radiance`を受け取るだけなので変わらない。

## SSGI

半解像度のテクスチャに書く。レイを散らすのでノイズが出て、隣の画素と前フレームの結果で均す必要があるため。

| 順 | 処理 | 出力 |
| --- | --- | --- |
| 1 | 法線の周りへレイを飛ばし、前フレームの色を読む。外れたレイは環境色 | `SSGIRaw`（`R11G11B10_FLOAT`） |
| 2 | 前フレームの結果と混ぜる（時間方向の蓄積） | `SSGI`（`RGBA16_FLOAT`。RGBに光、Aにビュー空間の深度） |
| 3 | 深度と法線を見て、境目を越えないようにぼかす | `SSGIBlurred`（`R11G11B10_FLOAT`） |

- Lightingは、深度の近い画素を優先して`SSGIBlurred`を拡大し、`IndirectDiffuse`へ渡す。
- 蓄積は、`MotionVector`で前の位置を求めて`PreviousSSGI`を読む。保存した深度と大きく違うとき、画面の外、履歴が無効なときは捨て、今の結果だけを使う。動いた敵の後ろから現れた床に残像を出さないため。
- レイの本数（初期値は1画素2本）、混ぜる割合、深度の許容差は、GPU時間と見た目で決める。
- Volumeの`SSGI`がOFFなら、3つの処理をどれも並びに足さず、環境色を使う。

## 環境色

SSRとSSGIが当たらなかったとき、OFFのとき、Forwardの間接光には、一様な環境色`ambientColor`を使う。[Volume](ScreenEffectShader.md#volume)の`Ambient`（`HDRColor`）で設定し、Volumeがなければ既定値のリニア`0.08`とする。`0.08`は今の`DefaultPBR`の環境光と同じ値だが、金属の面は間接光の計算が変わるので見た目も変わる。

空のテクスチャから環境光を作るようになったら、この色を置き換える。

## 色の扱い

**エンジンの中の色はすべてリニアで持つ。**sRGBになるのは、Inspectorのピッカー、色のテクスチャのファイル、画面への出力だけとする。

| 範囲 | 値 |
| --- | --- |
| BaseColor、Roughness、Metallicなど材質の値 | 0～1 |
| 光の強さ、Emission、`SceneColor`、SSR、SSGI | 0以上で上限なし |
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
- Scriptには`SetHDRColor`と`SetInstanceHDRColor`を足す。
- `DirectionalLight`は`color`と`intensity`のままにする。こちらの`intensity`はそのまま掛ける倍率で、0なら消灯になる。
- `DirectionalLight`と`UIImage`の色の型を`Color`に揃える。ライトの保存形式は3要素から4要素に変わるので、既存のSceneとPrefabを書き換える。

### テクスチャと画面出力

- 色空間の情報がないPNGは、sRGBとして読む。法線やRoughnessなどのデータ用のテクスチャは、`.meta`でリニアを指定する。
- `FinalColor`は`RGBA8_TYPELESS`で作り、CSからは`UNORM`のUAVとして、UIからは`UNORM_SRGB`のRTVとして書く。CSで書くときのsRGBへの変換は、エンジンが生成する入口が行う。
- EditorのGameとSceneの表示は、`RGBA8_UNORM`のSRVで値をそのまま読む。資源の形式は`TYPELESS`になるので、SRVの形式を明示する。
- ToneMapはKhronos PBR Neutralとする。約0.8までの色をほぼ変えず、それより明るい部分だけを圧縮する。露出は`_Exposure`で手動とし、自動露出は持たない。

段階1bで、既存のSceneの見た目は変わる。今はリニアの値をsRGBへ変換せずに表示しているためで、ライトの強さを一度調整し直す。

## シェーダーのレジスタとRoot Signature

描画とComputeで、同じRoot Signatureを使う。今の割り当てから次を変える。

| レジスタ | 変更 |
| --- | --- |
| `b1` `CameraBuffer` | ビューのテクスチャの表の先頭番号`viewTextures`、逆行列、前フレームのViewProjection、`ambientColor`、履歴が有効か、SSRのON/OFFを足す |
| `b3` `PerMaterial` | `.scrsh`では、その効果の`Properties`を入れる |
| `b5` `DrawConstants` | 4個から8個に増やす。`.scrsh`の入出力のテクスチャの番号に使う |
| `b6` `ShadingModelBuffer` | 新設。`.litsh`の`Properties` |
| `t1` `PreviousWorlds` | 新設。前フレームのWorld行列 |
| `s5`（影の比較） | ピクセルシェーダーだけから、すべてのStageへ広げる |

`b4`は廃止済みの番号で、使うと読み込みエラーになる契約があるため、使い回さない。

## 共通HLSL

今の`Common.hlsl`は物体ごとのデータ（`Instances`）を前提にした関数を含み、CSではコンパイルできない。複数の種類のシェーダーが使う関数を、次のファイルに分ける。

| ファイル | 中身 | 使う所 |
| --- | --- | --- |
| `Core.hlsl` | 時刻、カメラ、サンプラー、番号からテクスチャを得る関数 | 下のすべて |
| `Common.hlsl` | `TransformLocalToWorld`など、物体ごとのデータを使う関数 | `.matsh` |
| `GBuffer.hlsl` | `SurfaceData`、`CreateSurfaceData`、GBufferへの詰め込みと展開、法線の圧縮と復元、`SampleNormal`、深度からワールド座標を求める`GetWorldPosition` | GBuffer、Lighting、SSGI、`.litsh`、`.scrsh` |
| `Screen.hlsl` | `SampleScreen`など、画面のテクスチャを読む関数。`GBuffer.hlsl`も読み込む | `.scrsh`、SSGI、Lighting |
| `ScreenTrace.hlsl` | 深度の探索と、前フレームの色の読み取り | SSR、SSGI |
| `Shadow.hlsl` | 影の判定（今のまま） | Lighting、Forward |
| `PBR.hlsl` | 標準の光の計算 | Lighting、`.litsh` |

- **法線の圧縮と復元は`GBuffer.hlsl`だけに置く。**書く側と読む側で式がずれると、光の向きが少しだけ狂い、気づきにくいため。
- 圧縮した法線は、隣の画素と混ぜると違う向きになる。`SampleNormal`は補間せずに読んで復元する。
- 複数のファイルから読み込まれるので、すべてインクルードガードを付ける。今の`Common.hlsl`にはない。
- `.matsh`は今までどおり`Common.hlsl`を読み込めばよく、書き方は変わらない。

## メモリ帯域の見積もり

1920×1080の1ビューで、GPUメモリを読み書きする量を、テクスチャの形式とPassの構成から計算した。**実測ではない。**圧縮とキャッシュの効果を入れず、Materialのテクスチャと頂点の読み込みも含めていない。大きい所と桁を知るために使う。

| Pass | 1画素あたり | 1フレーム | 前提 |
| --- | --- | --- | --- |
| GBuffer | 45B | 93MB | 書き込み22B、深度8B、重なり1.5回 |
| Shadow | — | 134MB | 2048×2048×4枚の全面を1回、深度の読み書き8B |
| SSGI | 73B | 151MB | 半解像度、レイ2本、各16回の探索。蓄積とぼかしを含む |
| Lighting（SSRを除く） | 51B | 106MB | ShadingModelは2種類、影は1画素16B |
| SSR | 42B | 87MB | 画面の3割が対象、32回の探索 |
| Forward | 26B | 53MB | 空が2割、半透明が画面1枚分 |
| Bloom | 37B | 77MB | 5段 |
| ToneMap、SDRの効果1つ、UI、BackBufferへのコピー | 30B | 63MB | UIは画面の3割 |
| 合計 | — | 約765MB | |

| 構成 | 60FPS | 120FPS |
| --- | --- | --- |
| すべて | 約46GB/s | 約92GB/s |
| SSRとSSGIなし | 約32GB/s | 約63GB/s |

- EditorでGameとSceneを両方表示すると、およそ2倍になる。
- 大きいのはSSGI、Shadow、Lightingの順。GBufferを1枚（4B）減らしても、書き込みと読み込みを合わせて全体の3%ほどしか変わらない。
- 探索の1回は半解像度の1本で1画素あたり1B、SSRの対象の画素では4Bになる。SSRとSSGIの量は、回数にほぼ比例する。
- 減らすときは、レイの本数と探索の回数、Shadow Mapの解像度とカスケードごとの更新頻度、Bloomの途中の形式（`R11G11B10_FLOAT`にすると途中の分が半分）の順に見る。
- 実際に帯域が足りないかは、段階ごとのGPU時間とPIXなどの計測で判断する。

## 実装の段階

| 段階 | 内容 | 確認すること |
| --- | --- | --- |
| 1a | [RenderGraph](RenderGraph.md)を作り、今のShadow、Forward、UIを載せ替える | 見た目が載せ替え前と同じ。リサイズを繰り返してもDescriptorの使用数が増えない |
| 1b | HDRの`SceneColor`、`.scrsh`（1つのPassだけ）、ToneMap、色の扱い、`RenderType = UI` | 1を超える光がToneMapで圧縮される。ピッカーで選んだ色が、`Unlit`のUIでそのまま出る |
| 2 | `#pragma surface`、GBuffer、`HDRColor` | RenderDocで各GBufferの中身が正しい |
| 3 | Lighting、組み込みの`DefaultLit`、`DefaultPBR`の移行 | 直接光と影が、Forward版と同じに見える |
| 4 | `.litsh`、`Properties`、Lighting Window、Forwardからの利用 | 同じ`.litsh`で、GBufferとForwardの直接光が一致する |
| 5 | Volume、複数のPass、Bloom | 並べ替え、ON/OFF、値の変更が両ビューに反映され、保存して復元できる |
| 6 | `PreviousSceneColor`、前フレームのWorld行列、`MotionVector` | 止まった物は0、動いた物は動いた分の値になる |
| 7 | SSR | 床に敵が映り、動いても映り込みが遅れない。画面端で滑らかに消える |
| 8 | SSGI。先に空間方向のぼかし、最後に時間方向の蓄積 | 残像とノイズ、GPU時間 |

- どの段階でも、GameとSceneの両方のビュー、リサイズ、D3D12 Debug Layerのエラーがないこと、PassごとのGPU時間を確かめる。
- 段階3までは`ambientColor`の既定値、段階4までは`DefaultLit`だけで動かす。
- 段階6以降は、物理とスキニングの後に回してよい。段階5までで、描画の構成とシェーダーの書き方は固まる。
- 段階2で`AssetTests`の`RejectsUnsupportedGBufferBeforeRegistration`は前提が変わるので、GBufferの読み込みを確かめるテストに置き換える。

## 初版で扱わないもの

- Async Compute。SSGIまで作ってGPU時間が足りないときに検討する。
- SSAO。作るときは、Lightingの前に`AmbientOcclusion`を書くPassを足し、`.scrsh`を1つ選べる形にする。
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
