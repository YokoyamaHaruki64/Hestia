# RenderGraphの設計

描画のPassと、Passが読み書きするテクスチャを登録し、バリアとテクスチャの作成を自動にする。手書きの状態遷移を、読み書きの宣言に置き換えるための仕組みで、実行順は変えない。

2026-12-24に採用した設計で、まだ実装していない。今のバリアは[並列描画の結合とバリア](ParallelRender.md#結合とバリア)のとおり手書きで、[Hybrid Pipelineの段階1a](HybridPipeline.md#実装の段階)で置き換える。

## 範囲

| 行う | 行わない |
| --- | --- |
| 読み書きの宣言からバリアを決める | 実行順の自動並べ替え |
| テクスチャの作成とリサイズ | 使われないPassの自動削除 |
| まだ書いていないテクスチャを読むPassの検出 | テクスチャどうしのメモリの共有 |
| Pass名をRenderDocの表示とGPU計測の区間名に使う | Async Compute |

**`Add`した順番が、そのまま実行順になる。**`SceneColor`を読んで書く効果どうしの前後のように、読み書きの関係だけでは決まらない順番があり、結局は人が決める必要がある。Passは20個前後なので、手で並べた方がコードから順番を読める。Passの登録が複数の場所に散らばって順番を把握できなくなったら、宣言を使って並べ替えを足す。

## 型

```cpp
enum class TextureAccess
{
    Read,           // SRV。ピクセルシェーダーとCSの両方から読める状態
    RenderTarget,
    DepthWrite,
    Write,          // CSからのUAVへの書き込み
};

struct TextureUse
{
    TextureId texture;      // ビューのテクスチャの表の番号
    TextureAccess access;
    bool clear = false;     // Passの前にクリアする。RenderTargetとDepthWriteだけ
};

struct GraphPass
{
    std::string_view name;
    std::vector<TextureUse> uses;
    IRenderPass* pass = nullptr;                        // 非所有。ラスタライズもCSも同じ契約
    std::vector<D3D12_RESOURCE_BARRIER> barriers;       // Buildが決める
};
```

ラスタライズもCSも、記録は`IRenderPass::Execute`で行う。グラフは中身の違いを知らない。

| Passの実体 | 数と所有 |
| --- | --- |
| Shadow、GBuffer、Forward、UI、SSGIの3つ、Lighting、ToneMap | 種類ごとに1つ。`DX12Backend`が所有する |
| `ScreenEffectPass` | `.scrsh`の`Pass`ごとに1つ。PSOと一緒に、`.scrsh`を読み込んだときに作る |

`ScreenEffectPass`は、`Input`と`Output`の番号と`Properties`の定数のアドレスを、ビューごとの作業データとして持つ。値は、Frame Setupで`AddEffects`が書く。`Execute`の引数を増やさずに、効果ごとの違いを渡せる。 [IRenderPass](../RenderPass.md#irenderpass)

## 組み立てから提出まで

```cpp
graph.Clear();
graph.Add({ "GBuffer", {{GBuffer0, RenderTarget}, {SceneDepth, DepthWrite}, ...}, &m_gbufferPass });
graph.Add({ "Shadow",  {{ShadowMap, DepthWrite}}, &m_shadowPass });
...
graph.Add({ "Lighting", {{GBuffer0, Read}, {ShadowMap, Read}, {SceneColor, Write}, ...}, &m_lightingPass });
graph.Add({ "Forward", {{ShadowMap, Read}, {SceneColor, RenderTarget}, {SceneDepth, DepthWrite}}, &m_forwardPass });

AddEffects(graph, volume.hdr);      // Volumeの並び順のまま、有効な効果のPassを足す
graph.Add({ "ToneMap", {{SceneColor, Read}, {FinalColor, Write}}, &m_toneMapPass });
AddEffects(graph, volume.sdr);

graph.Add({ "UI",      {{FinalColor, RenderTarget}}, &m_uiPass });
graph.Build(viewTextures);
```

| 段階 | 実行する所 | 内容 |
| --- | --- | --- |
| 組み立て | Frame Setup | ビューごとに毎フレーム、有効なPassだけを足す |
| `Build` | Frame Setup | 足りないテクスチャを作り、Passごとのバリアを決める |
| 記録 | ジョブ | バリア、クリア、`Execute`の順に記録する |
| 提出 | Submit | できたリストをPassの順に並べる |

- 効果をOFFにしたら、そのPassを足さないだけで済む。バリアは毎フレーム決め直すので、自然につながる。
- バリアは記録の前に決まるので、並列に記録しても順番は崩れない。状態の追跡を書き換えるのは、`Build`を行うレンダースレッドだけになる。
- バリアとクリアを記録するのはグラフで、Passの`Execute`は記録しない。

### ジョブの分け方

- ラスタライズのPass（`RenderTarget`か`DepthWrite`を使うPass）は、1つを1つのジョブにする。中の分割も今と同じ。
- **連続するCSのPassは、まとめて1つのジョブと1本のCommandListに記録する。**CSのPassはDispatchを数個記録するだけなので、分けるとリストとジョブの管理の方が重くなる。Bloomの10個のPassとToneMapも1本に収まる。
- `PassOutput`は記録中のリストを1本持ち、バリアとCSのPassはそこへ続けて記録する。自分でリストを借りて並列に記録するPassは、そのリストを先に閉じ、順番を保つ。

### バリアの決め方

`Build`はPassを上から1回だけたどる。テクスチャごとに今の状態を覚えておき、Passが必要とする状態と違えば遷移を足して、状態を更新する。最後の状態は次のフレームへ引き継ぐ。

- `Write`が続くときは、状態が同じでもUAVバリアを足し、前の書き込みを待つ。
- 1つのPassの前のバリアは、1回の`ResourceBarrier`にまとめる。
- このフレームでまだ書いていないテクスチャを`Read`するPassがあれば、Pass名とテクスチャ名を出してFatalにする。`Previous`で始まるテクスチャは除く。

## ビューのテクスチャの表

画面の大きさで作るテクスチャは、ビューごとの表で持つ。GameとSceneは大きさが違い、同じフレームで両方を描くため、共有しない。

- **並びは全ビューで同じにする。**作るかどうかにかかわらず、名前ごとに決まった番号の場所をDescriptor Heapに確保する。シェーダーが使う番号は「先頭番号＋名前の番号」になり、ビューの切り替えは`CameraBuffer`の先頭番号`viewTextures`を差し替えるだけで済む。
- 作っていない場所にはnull Descriptorを置く。読むと0になる。
- 各場所はSRVとUAVを1つずつ持つ。
- `.scrsh`の`Textures`は、シェーダー名と組にして登録する。別の効果に同じ名前があってもぶつからない。番号は`.scrsh`を読み込んだときに決める。
- 表の大きさは固定とし、超えたらFatalにする。

```hlsl
#define SceneDepth GetTexture2D(viewTextures + 1)
```

### 作成と破棄

- エンジンのテクスチャは、使うPassを初めて足したときに作る。
- ポストプロセスで往復に使う画像（`SceneColor`用の3枚と`FinalColor`用の2枚）は、効果の有無や数にかかわらず、ビューの描画先と一緒に最初から作る。効果をONにしたときに引っかからず、数による場合分けも要らないため。
- `.scrsh`のテクスチャは、Volumeの一覧に入った時点で、OFFでも作る。演出の途中で初めてONにしたときに引っかからないようにするため。
- ビューの大きさが変わったとき、またはビューを破棄したときに全部捨てる。一覧から外した効果のテクスチャも、次のリサイズまで残す。
- 作り直しは、同じ番号のDescriptorへ上書きする。リサイズはGPUの完了を待ってから行うので安全に書き換えられる。今のSRVの作成は毎回新しい番号を使うため、リサイズを繰り返すとHeapの上限を超えてFatalになる。段階1aで直す。
- 複数のフレーム分は持たない。GPUは1本のキューで順番に実行する。

## 前フレームの画像

前フレームの画像はコピーしない。同じ大きさの画像を2枚持ち、書く画像と読む画像をフレームごとに入れ替える。

![前フレームの画像の切り替え](RenderGraphPreviousImage.svg)

フレームNで画像1に書いた色は、次のフレームでは書き換えずにそのまま残っている。フレームN+1で`PreviousSceneColor`が画像1を指すようにすれば、前フレームの色として読める。

入れ替えは、ビューごとに指す先の違う表を2つ用意し、`viewTextures`に渡す先頭番号を交互に変えて行う。

| 名前 | 表A | 表B |
| --- | --- | --- |
| `SceneColor` | 画像1 | 画像2 |
| `PreviousSceneColor` | 画像2 | 画像1 |
| `SceneDepth`など、ほかの名前 | 同じ画像 | 同じ画像 |

- 表の中身は、作成とリサイズのときに書くだけになる。GPUが前のフレームを処理している間に、Descriptorを書き換えずに済む。
- 切り替えるのは、そのビューを描いたフレームだけとする。直前のフレームで描いていないビュー、初回、リサイズの直後は、履歴を無効として`CameraBuffer`で伝える。
- `Previous`を持てるのは、エンジンが決めたテクスチャだけとする。初版は`PreviousSceneColor`と`PreviousSSGI`。

## 同じ名前を読んで書くPass

`.scrsh`の`Input`と`Output`に、同じ`SceneColor`か`FinalColor`を書ける。このとき、読む画像と書く画像は別にし、書き終わったら名前の向き先を新しい画像に替える。同じ画像を直接書き換えると、隣の画素を読む処理（BloomやDoF）で、書き換わる前と後の値が混ざるため。

向き先の入れ替えは`AddEffects`が`GraphPass`を作るときに行い、`Build`はふつうの読み書きとして扱う。実際の番号は`b5`で渡すので、`.scrsh`は入れ替えを意識しない。

### `SceneColor`

`SceneColor`、`PreviousSceneColor`、ポストプロセス用の3枚を使う。効果は、最初に`SceneColor`を読み、`PreviousSceneColor`の画像と3枚目へ交互に書く。

| 順 | 読む画像 | 書く画像 |
| --- | --- | --- |
| 1つ目の効果 | `SceneColor` | `PreviousSceneColor`の画像 |
| 2つ目の効果 | `PreviousSceneColor`の画像 | 3枚目 |
| 3つ目の効果 | 3枚目 | `PreviousSceneColor`の画像 |

- `PreviousSceneColor`を読むのはLightingまでで、ポストプロセスのときには要らない。書き込み先に使っても、次のフレームではその画像が`SceneColor`になり、全画素が書き直される。
- 効果をかける前の`SceneColor`には書かない。次のフレームの`PreviousSceneColor`になるため。2枚だけで往復すると、2つ目の効果で上書きされてしまう。

### `FinalColor`

前フレームの値を使わないので、2枚で往復する。

最後の結果が必ず同じ1枚に入るように、ToneMapがどちらから書き始めるかを、有効な効果の数で決める。UI、Editorの表示、BackBufferへのコピーは、いつもその1枚を使う。

## Async Computeを入れるとき

SSGIまで作ってGPU時間が足りないときに検討する。候補は、Shadowと重ねるSSGI。どのPassを待つかは読み書きの宣言から決められるが、Compute用のキュー、キューの間のFence、キューごとに使える状態の制限は、そのとき足す。

## 確認すること

- 今のShadow、Forward、UIを載せ替えて、見た目とDebug Layerの結果が変わらない。
- 読み書きの宣言からバリアの列が正しく決まること（遷移、連続する`Write`、前フレームからの引き継ぎ）は、GPUなしの単体テストで確かめられる。
- 効果が0、1、2、3個のときに、効果をかける前の`SceneColor`が次のフレームの`PreviousSceneColor`になり、`FinalColor`の結果が決まった1枚に入る。
- 片方のビューを隠してから戻しても、古い履歴を読まない。

## 関連

- [Hybrid Rendering Pipeline](HybridPipeline.md)
- [ScreenEffectShader](ScreenEffectShader.md)
- [並列描画](ParallelRender.md)
- [Bindless](Bindless.md)
- [RenderPass](../RenderPass.md)
