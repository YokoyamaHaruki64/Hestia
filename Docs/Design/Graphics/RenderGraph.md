# RenderGraphの設計

並んだPassの読み書きの宣言から、テクスチャの枚数、書き込み先、バリアを決める。テクスチャは名前で共有し、エンジンのPassも`.scrsh`のPassも、同じ名前を読み書きしてつながる。

## 役割の分担

| 型 | 受け持つこと |
| --- | --- |
| [RenderPipeline](../../../Engine/Include/Graphics/RenderPipeline.h) | Passの実体を持ち、どの順で実行するかを決める |
| [RenderGraph](../../../Engine/Include/Graphics/RenderGraph.h) | 1ビュー分のPassを並び順のまま受け取り、テクスチャの使い方とバリアを決める |
| [TextureCatalog](../../../Engine/Include/Graphics/TextureCatalog.h) | テクスチャの名前、形式、大きさの一覧。全ビューで共通 |
| [ViewTextures](../../../Engine/Include/Graphics/ViewTextures.h) | 1ビュー分のテクスチャの実体と、名前ごとの「今の画像」 |
| `DX12Backend` | 1フレームの順序、値の転送、ジョブの発行、提出 |

| 行う | 行わない |
| --- | --- |
| 読み書きの宣言からバリアと書き込み先を決める | 実行順の自動並べ替え |
| 使われている名前のテクスチャだけを作る | 使われないPassの自動削除 |
| 書くPassのない名前を読むPassの検出 | テクスチャどうしのメモリの共有 |
| Pass名をログとGPU計測の区間名に使う | Async Compute |

**足した順番が、そのまま実行順になる。**`SceneColor`を読んで書く効果どうしの前後のように、読み書きの関係だけでは決まらない順番があり、結局は人が決める必要がある。並べ替えなければ、コードの並びがそのまま実行順として読める。

## 型

```cpp
enum class TextureAccess
{
    Read,           // SRV。ピクセルシェーダーとCSの両方から読める状態
    RenderTarget,
    DepthWrite,
    Write,          // CSからのUAVへの書き込み。画面全体を書き直す
};

struct TextureUse
{
    TextureId id;
    TextureAccess access;
    bool clear = false;     // Passの前にクリアする。RenderTargetとDepthWriteだけ
};

struct RenderPassDesc
{
    std::string_view name;
    std::vector<TextureUse> uses;       // 読むもの、書くものの順
    GpuBreakdownCategory category;
};
```

- Passは`RenderPassDesc`をコンストラクタで`IRenderPass`へ渡し、作った後は変えない。ラスタライズもCSも同じ契約で、グラフは中身の違いを知らない。 [IRenderPass](../RenderPass.md#irenderpass)
- エンジンのPass（Shadow、GBuffer、Lighting、Forward、UI）は種類ごとに1つ、`.scrsh`は`Pass`の宣言ごとに`ComputePass`を1つ持つ。どちらも`RenderPipeline`が所有する。
- `GraphPass`は、Pass1つの1ビュー分の実行内容で、使う画像、シェーダーが引く番号の表、バリア、`.scrsh`の値を持つ。`Execute`にはこれを渡す。

```cpp
LightingPass::LightingPass() : IRenderPass({ "Lighting", { { GBuffer0, Read }, { GBuffer1, Read }, { GBuffer2, Read },
    { GBuffer3, Read }, { MaterialMetadata, Read }, { SceneDepth, Read }, { ShadowMap, Read },
    { IndirectDiffuse, Read }, { IndirectSpecular, Read }, { SceneColor, Write } }, GpuBreakdownCategory::Lighting })
```

## Passの並び

`RenderPipeline`は`std::vector<std::unique_ptr<IRenderPass>>`を持ち、起動時にエンジンのPassを実行順に足す。Passを増やすときに変えるのは、ここだけになる。

`.scrsh`は、読み込んだときに中のPassへ展開して登録し、差し込む位置を1度だけ決める。

| 効果 | 差し込む位置 |
| --- | --- |
| Lightingが読む名前へ書くPassを1つでも持つ（SSR、SSGI） | Lightingの直前 |
| それ以外（Bloom、ToneMap、FXAAなど） | Forwardの直後 |

同じ位置に入る効果は、フレームの設定（`RenderSettings::effects`）の並び順で足す。この並びは、Volumeの`hdr`、ToneMap、`sdr`の順に作られる。 [実行される場所](ScreenEffectShader.md#実行される場所)

- OFFの効果も、OFFの印を付けて足す。テクスチャの使い方を数えた後、`Build`が取り除く。
- そのビューが使わないPass（影のないビューのShadow）は、`IsUsed`が`false`を返し、並びに入らない。テクスチャも作らない。

## 組み立てから提出まで

| 段階 | 実行する所 | 内容 |
| --- | --- | --- |
| `AddPasses` | Frame Setup | ビューごとに毎フレーム、全Passを足す |
| `CollectUsages` | Frame Setup | 名前ごとに、要る枚数と使い方を数える。前と違えば実体を作り直す |
| `Build` | Frame Setup | OFFのPassを除き、画像とバリアを決める |
| 記録 | ジョブ | バリア、クリア、`Execute`の順に記録する |
| 提出 | Submit | できたリストをPassの順に並べる |

- バリアは記録の前に決まるので、並列に記録しても順番は崩れない。状態の追跡を書き換えるのは、`Build`を行うレンダースレッドだけになる。
- 毎フレーム決め直すので、効果をOFFにしても前後のPassは自然につながる。
- バリアとクリアを記録するのはグラフで、Passの`Execute`は記録しない。

### ジョブの分け方

- ラスタライズのPassは、1つを1つのジョブにする。中の分割はPassに任せる。
- **連続するCSのPassは、まとめて1つのジョブにする。**CSのPassはDispatchを数個記録するだけなので、分けるとリストとジョブの管理の方が重くなる。SSGI・SSR・Lightingの並びも、Bloomの10個のPassとToneMapも、それぞれ1本のCommandListに収まる。
- `PassOutput`は記録中のリストを1本持ち、バリアとCSのPassはそこへ続けて記録する。自分でリストを借りて並列に記録するPassは、そのリストを先に閉じ、順番を保つ。

### バリアの決め方

`Build`はPassを上から1回だけたどる。画像ごとに今の状態を覚えておき、Passが必要とする状態と違えば遷移を足して、状態を更新する。最後の状態は次のフレームへ引き継ぐ。

- `Write`が続くときは、状態が同じでもUAVバリアを足し、前の書き込みを待つ。
- 1つのPassの前のバリアは、1回の`ResourceBarrier`にまとめる。

### 書かれていない名前を読むPass

前に書くPassのない名前を読むと、黒（全成分0）が読める。Pass名とテクスチャ名をErrorで1回だけ出し、描画は続ける。`.scrsh`を編集している途中や、Volumeでの並べ替えでも起きるので、Fatalにはしない。

次の名前は、書くPassがなくても正常なので、Errorを出さない。

- `ShadowMap`。影のないビューでは作らない。
- `IndirectDiffuse`、`IndirectSpecular`。書く効果がなければ、Lightingが環境色で補う。アルファの0が「値がない」を表すので、代わりの黒はアルファも0にする。
- `Previous`で始まる名前。最初のフレームには前フレームがない。

## ビューのテクスチャの表

**テクスチャは名前で共有する。**`TextureCatalog`が、エンジンの名前に`.scrsh`の`Textures`で宣言した名前を足し、名前ごとに1つの番号（`TextureId`）を割り当てる。番号は全ビューで共通とする。

- 別の`.scrsh`が宣言した名前も読める。宣言できるのは1つのファイルだけで、2つ目の宣言は読み込みエラーにする。
- `Input`に書いた名前は、後から読み込む`.scrsh`が宣言するかもしれないので、読み込みのときには確かめない。宣言がなければ、実行のときに「書かれていない名前」として扱う。
- 名前は128個までとし、超えたらFatalにする。

実体はビューごとに`ViewTextures`が持つ。GameとSceneは大きさが違い、同じフレームで両方を描くため、共有しない。

シェーダーへは、名前の番号からSRVの番号を引く表`TextureBuffer`（`b7`）を、Passごとに渡す。

```hlsl
#define GetScreenTextureIndex(id) textureIndices[(id) / 4][(id) % 4]
#define SceneDepth GetTexture2D(GetScreenTextureIndex(1))
```

- 表に入るのは、そのPassが`Read`で宣言した名前だけとする。宣言していない名前を読むと黒になるので、宣言の漏れに気づける。
- 同じ名前が指す画像はPassごとに変わるが、シェーダーは名前だけを書けばよい。

### 作成と破棄

- 並んだPassが使う名前だけを作る。書くPassがない名前は作らない。
- **OFFの効果が使うテクスチャも作る。**演出の途中で初めてONにしたときに引っかからないようにするため。Volumeの一覧から外すと解放する。
- 使い方（枚数、用途、前フレームが要るか）かビューの大きさが変わったら、GPUの完了を待ち、そのビューの分をすべて作り直す。前フレームの画像もなくなる。
- 作り直しは、同じ番号のDescriptorへ上書きする。リサイズを繰り返しても、Descriptorの使用数は増えない。
- 複数のフレーム分は持たない。GPUは1本のキューで順番に実行する。

作り直しはGPUの完了を待つので、そのフレームだけ描画が止まる。ゲーム中に起きるのは、使うテクスチャの違うVolumeへ`priority`で切り替えたときと、影の有無が変わったときになる。効果のON/OFFと値の変更では起きない。

## 同じ名前を読んで書くPass

`Input`と`Output`に、同じ名前を書ける。読む画像と書く画像は別になり、書いた後は、名前が新しい画像を指す。同じ画像を直接書き換えると、隣の画素を読む処理（BloomやDoF）で、書き換わる前と後の値が混ざるため。

1つの名前は複数の画像を持ち、`ViewTextures`が「今の画像」を切り替える。

| 使い方 | 選ぶ画像 |
| --- | --- |
| `Read` | 今の画像 |
| `RenderTarget`、`DepthWrite` | 今の画像へ描き足す。まだなければ、空いている画像を今の画像にする |
| `Write` | 空いている画像へ書き、それを今の画像にする |

枚数は、Passの並びから数える。1回しか書かれない名前は1枚、2回以上書かれる名前は2枚で往復する。前フレームを読まれる名前は、さらに増える（次の節）。

UI、Editorの表示、BackBufferへのコピーは、`FinalColor`の今の画像を使う。どの画像で終わるかを、効果の数から計算する必要はない。

## 前フレームの画像

名前の前に`Previous`を付けると、前フレームの画像を読める。`SceneColor`に限らず、`.scrsh`で宣言した名前にも使える（SSGIの`PreviousSSGIHistory`）。

画像はコピーしない。**そのフレームで最初に書かれた画像**を次のフレームまで書き換えずに残し、`Previous`の名前がそれを指すようにする。

![前フレームの画像の切り替え](RenderGraphPreviousImage.svg)

- 最初に書かれた画像を残すのは、`PreviousSceneColor`に、ポストプロセスをかける前の色を使うため。Forwardは最初の画像へ描き足すので、Forwardの結果も含む。 [前フレームの色](HybridPipeline.md#前フレームの色)
- 書き込み先は、今の画像、前フレームの画像、このフレームで最初に書いた画像を避けて選ぶ。前フレームを読まれる名前は、書かれる回数より1枚多く、最大で4枚持つ。
- 直前のフレームで描いていないビュー、初回、作り直した直後は、前フレームがないものとして黒を渡す。`CameraBuffer`の`hasPreviousFrame`でも伝える。
- `Previous`で始まる名前は宣言できない。

## Async Computeを入れるとき

GPU時間が足りないときに検討する。候補は、Shadowと重ねるSSGI。どのPassを待つかは読み書きの宣言から決められるが、Compute用のキュー、キューの間のFence、キューごとに使える状態の制限は、そのとき足す。

## 確認すること

- 効果が0、1、2、3個のときに、効果をかける前の`SceneColor`が次のフレームの`PreviousSceneColor`になり、`FinalColor`に最後の結果が入る。
- 片方のビューを隠してから戻しても、古い前フレームの画像を読まない。
- リサイズを繰り返しても、Descriptorの使用数が増えない。
- D3D12 Debug Layerにエラーが出ない。

枚数の数え方とバリアの列を確かめる自動テストは、まだない。

## 関連

- [Hybrid Rendering Pipeline](HybridPipeline.md)
- [ScreenEffectShader](ScreenEffectShader.md)
- [並列描画](ParallelRender.md)
- [Bindless](Bindless.md)
- [RenderPass](../RenderPass.md)
