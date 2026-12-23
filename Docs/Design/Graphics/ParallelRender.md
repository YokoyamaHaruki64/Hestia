# 並列描画の設計

レンダースレッドの描画処理を、パス単位で[JobSystem](../JobSystem.md)のワーカーへ分担する。どのビューでも重いのはRecordで、パスごとに分離できるため、パスを並列に実行し、各パスの中もさらに分割する。

[全体設計](../../Architecture.md) ・ [設計方針](../../DesignPrinciples.md) ・ [レンダースレッドの設計](RenderThread.md) ・ [RenderPass](../RenderPass.md) ・ [RenderWorld](RenderWorld.md)

## 範囲と前提

- レンダースレッドとメインスレッドの境界（`RenderFramePacket`）は変えない。ワーカーはECSやGameの可変の状態を参照しない。
- GPUへの送信はDirect Queue 1本のまま行う。並列にするのはCPUでの準備と記録だけで、Copy QueueやAsync Computeは追加しない。
- パスの順番とバリアは、レンダースレッドが手書きで決める。バリアは、[Hybrid Pipelineの段階1a](HybridPipeline.md#実装の段階)で[RenderGraph](RenderGraph.md)に置き換える。順番を手で決めることと、並列に記録する範囲は変わらない。
- ImGuiのOverlayは、今のままレンダースレッドで最後に記録する。ImGuiのバックエンドはスレッドセーフではないため。

## フレームの流れ

```
レンダースレッド
 1. Frame Setup ：コマンドの消化、転送、共有して読むだけのデータの確定、計画の作成
 2. 発行        ：パス×ビューの数だけ AddBatch で IRenderPass::Execute を発行する（先頭の1件を除く）
 3. 自分の分    ：先頭の1件（最初のビューの Forward）は自分で Execute を呼び、残りを Wait で待つ
 4. Submit      ：ビューごとにパスの順で、パス間のリストを挟んで CommandList を並べ、統計を合流して送信する
 5. Overlay     ：ImGui を記録し、Present する
```

- レンダースレッドはパスの完了を`Wait`で待ち、`HelpWait`は使わない（[JobSystemの利用規則](../JobSystem.md#利用規則)）。代わりに1件を自分で処理して、待ちの間に何もしない時間を減らす。自分で処理するパスの中の分割ジョブは、ほかのパスと同じく`HelpWait`で待つ。
- 重いパスを自分で処理できるよう、ビューごとにForward、Shadow、UIの順に並べ、先頭を自分の分にする。影を描かないビューのShadowと、UIを描かないビューのUIはジョブにしない。
- 各`Execute`の出力は、パスとビューで決まる位置に置く。ジョブが終わった順番は結果に影響しない。順番を守る必要があるのは、4のSubmitでの結合とバリアの組み込みだけである。

## IRenderPass

パスは`IRenderPass::Execute(context, viewIndex, output)`の1つだけの契約で、1ビュー分をジョブの中で準備して記録する。契約、`PassExecuteContext`・`PassOutput`の中身、段階の分け方は[RenderPassのIRenderPass](../RenderPass.md#irenderpass)に定める。この文書は、それを並列に実行するための規則を定める。

## 共有して読むだけのものと、ジョブ単位で持つもの

規則は2つだけとする。

- **共有して読むだけのもの**は、Frame Setupでレンダースレッドが確定させ、パスのジョブの実行中は誰も書かない。
- **ジョブ単位で持つもの**は、そのジョブだけが書く。Submitでレンダースレッドがパスの順に集める。

| 分類 | 対象 |
| --- | --- |
| 共有して読むだけ（Frame Setupで確定） | PSO（足りないものはここで作る）、Material定数とそのアドレス（ここで転送する）、Mesh・Texture・Descriptor、Camera・Lightの定数、`RenderWorld`の登録データ（Staticの再パックもここで済ませる）、計画（パスの一覧と順番、描画先、バリア、Timestampの割り当て） |
| ジョブ単位（パスのビューごとの作業データ） | 収集結果（`RenderItem`・`DrawCommand`）、範囲ごとの出力バッファ、バッチ列、段階ごとの時間、描画件数 |
| ジョブ単位（記録ごと） | プールから借りたCommandList、予約したInstanceデータの領域 |
| レンダースレッドだけが書く | Frame Setupでの上記の確定、Submitでのパス間のリストの記録、描画先の状態の追跡、統計の提出、`ExecuteCommandLists` |

### RenderWorldの読み取り

パスは`const RenderWorld&`を受け取り、`RenderWorld::CullFrustum`（`const`）で自分の`VisibleSet`へ集める。`RenderWorld`を書き換えるのはFrame Setupだけとする。読み取りの契約とStaticの再パックは[RenderWorldの可視分パック展開](RenderWorld.md#可視分パック展開案1renderobjectrefなし)に定める。

### パス内の範囲ごとの出力

パスの中で分割したジョブは、**範囲（ジョブの番号）ごとのバッファ**に書く。スレッドごとのバッファにはしない。どのスレッドがどの範囲を実行するかは毎回変わるため、スレッド単位で集めると結合の順番が変わり、キーが同じコマンドの並びがフレームごとに変わってしまう。

- バッファはパスのビューごとの作業データとして`std::vector<std::vector<...>>`（範囲の番号ごと）で持つ。範囲iのジョブは要素iにだけ書くので、ロックは要らない。
- 結合は範囲の順に行う。
- 初期化は`Execute`の最初に行う。範囲の数を決めて各バッファを`clear()`し、容量は残す。

## 共通ユーティリティ

複数のパスが使う処理は、パスの中や基底クラスには置かず、`Graphics/RenderPassUtility.h`の自由関数にまとめる。Forward・Shadow・UI・将来のGBufferが必要なものを呼ぶ。

| 関数 | 内容 |
| --- | --- |
| `RunRanges` | 範囲の0番を呼び出したスレッドで実行し、残りを`AddBatch`で発行して`HelpWait`で待つ。範囲ごとのCPU時間を合計して返す |
| `CullFrustumInRanges` | 範囲カリングと範囲の結合。登録をSIMDのブロック（4件）単位の範囲に分けて範囲ごとのバッファへ集め、範囲の順に1列へまとめる。添字は結合後の位置へずらす。範囲が1つなら`RenderWorld::CullFrustum`で直接集める |
| `RecordBatchRanges` | 並列記録。バッチ列を範囲に分け、範囲ごとに記録器を借りて共通の状態を設定し、記録して`Close`する。リストは範囲の順に出力へ足す |
| `SetViewTarget` | ビューの描画先・Viewport・Scissor・Camera・Lightの定数を設定する |
| `SortCommandsByKey` | コマンド列を`sortKey`の昇順に基数ソートする（下の「Sort」） |
| `BuildBatches` | 並べ替え済みのコマンド列から、キーが同じ範囲を1 Drawにまとめる |
| `SubmitPassStats` | Submitで、出力の統計を描画統計として提出し直す |

範囲の数は、1範囲あたりの最小件数（カリングは4096件、記録は16バッチ）と、ワーカー数＋1の小さい方とする。

### Sort

ForwardとShadowは、128ビットのキー（`SortKey`）の基数ソートでコマンドを並べ替える。キーは、カリングでコマンドを作るときに一緒に付ける。

| 対象 | 上位64ビット | 下位64ビット（共通） |
| --- | --- | --- |
| 不透明・影 | `RenderQueue` 16、Shader 24、Pass 8、空き16 | Mesh 24、SubMesh 16、Material 24 |
| 透明 | `RenderQueue` 16、奥行き32（奥ほど小さい）、Pass 8、空き8 | 同上 |

- Shader・Mesh・MaterialはHandleの`index`、PassはShaderの中の番号をそのまま入れる。ハッシュやアドレスを使わないので、不透明と影ではキーが同じなら描画の内容も同じになり、`BuildBatches`はキーの比較だけでまとめられる。並びも実行ごとに変わらない。
- 不透明と透明は、`VisibleSet`の別の列（`commands`・`transparentCommands`）に集める。透明は奥から手前の順を守るため、まとめずに1件ずつ記録する。奥行きはAABBの中心で求める。
- 影は描く順に意味がないので、`RenderQueue`を0にして同じ描画状態をまとめる。
- 下位の桁から8ビットずつ振り分ける。全件が同じ値の桁は並びが変わらないので飛ばす。番号は小さい値に偏るため、128ビットでも実際に使う桁は少ない。
- 振り分けは、パスのビューごとの作業配列との間で交互に行い、最後に結果のある方をコマンド列にする（`std::vector`の交換）。同じキーの並びは、集めた順のまま保つ。
- 直列で行う。範囲ごとの並列化（範囲ごとに値の数を数え、範囲の順に書き込み位置を決める）は、直列で足りないと分かってから行う。

## Instanceデータの転送領域

各記録器（`DX12CommandRecorder`）は、Uploadページから64KBのブロックをまとめて予約し、バッチの領域はそこから256バイト境界で切り出す。

- 予約は`DX12Frames`のmutexの中で位置を決める。1つの予約は1MBのページをまたがないので、収まらない予約は次のページの先頭へ置く。ページの追加も同じロックの中で行う。
- ブロックに収まらない領域が要るときだけ、次のブロック（必要量が64KBを超えるならその大きさ）を予約し、前のブロックの残りは捨てる。ロックは数バッチに1回になる。
- 草案では記録範囲ごとにバッチのサイズの列を先に求めて一度に予約するとしていたが、記録の途中でUIのように大きさが決まる転送もあるため、ブロックの予約にした。

## CommandListとAllocatorのプール

- `DX12Backend`の初期化で、`FrameContext`ごとにAllocatorとCommandListの組を指定した数だけ作る。フレームの途中で初めて作ると、作成のコストがそのフレームにだけ乗るためである。数は設定で渡し、既定は64本とする（数万オブジェクトでShadowのカスケードも分割して記録し、パスも増えていくことを見込んだ値）。将来はProjectSettingsで変えられるようにする。
- 記録範囲は、プールから組を1つ借りて記録し、`Close`する。取り出しはmutexで守る。
- 足りない場合は、同じロックの中でその場で組を足し、最初の1回だけWarningをログに出す。本数は描画の内容（ビュー数、分割数、パス数）で自然に変わる量のため、JobSystemの容量のようにFatalにはしない。DeviceのCommandListの作成はスレッドセーフなので、ワーカーから足してよい。
- フレームごとに使った本数の最大値をProfilerに出し、既定値の見直しに使う（未実装。今は不足時のWarningだけ）。1つのCommandListを複数のスレッドから同時に記録せず、1つのAllocatorに記録中のリストを複数関連付けない。
- Allocatorは、そのフレームのFence完了後にResetする。
- 各リストには、そのリストの描画に必要な状態をすべて設定する（Descriptor Heap、Root Signature、フレーム・Camera・Lightの定数、描画先、Viewport・Scissor）。

## 結合とバリア

レンダースレッドがSubmitで、ビューごとに次の順で並べ、1回の`ExecuteCommandLists`で送る。

```
ビューごと
  [パス間] ShadowMap を DEPTH_WRITE へ遷移・クリア
  [Shadow] カスケード0〜3の記録
  [パス間] ShadowMap を PIXEL_SHADER_RESOURCE へ、描画先を RENDER_TARGET・DEPTH_WRITE へ遷移・クリア
  [Forward] 範囲の順
  [UI]
全ビューの後
  [Overlay] 描画先を PIXEL_SHADER_RESOURCE へ遷移、ImGui、BackBuffer の遷移
```

- 状態遷移とクリアは、パスの記録から外して**パス間のリスト**に記録する。直列の実装で`ShadowPass::BeginView`・`EndView`、`DX12Presentation::BeginDraw`が行っていた遷移とクリアがこれに当たる。描画先の設定・Viewport・Scissorは、各パスのリストが自分で行う。
- 描画先の状態の追跡（`DXRenderTarget`の`colorState`・`depthState`）は、パス間のリストを記録するレンダースレッドだけが更新する。記録を並列にすると、記録の順に状態を書き換える今の方式は成り立たないため。
- 同じ状態で描くパスの中の分割境界には、バリアを足さない。

## 計測

計測の分類と提出の流れは[Profiler](../Profiler.md)に定める。

- **レンダースレッドの時間**：`Frame Setup`・`Own Pass`・`Submit`・`Pass Wait`などに分ける。 [Render Thread](../Profiler.md#render-thread)
- **Render Passes**：全スレッドの合計のBuild・Sort・Recordの時間。パスが`PassOutput`に書き、Submitで提出する。 [Render Passes](../Profiler.md#render-passes全スレッドの合計)
- **描画件数とカリング件数**：パスは`PassOutput`のローカルな木に足すだけで、Submitでレンダースレッドがパスの順に提出し直す。Profiler側のAPIも、Scene・GameのStatsオーバーレイも変えない。
- **GPU計測**：区間の添字は予約のたびに取り、範囲に分けたパスはリストごとに同じ名前の区間を持つ。 [GPU](../Profiler.md#gpuphase-2--step-2-a)

## 直列の実装からの変更点

| 直列の実装 | 変更後 |
| --- | --- |
| `DX12Backend::RecordView`が`CollectVisible`（今の`CullFrustum`）を呼び、カリングとコマンドの構築をパスの外で行う | パスの`Execute`の中のBuildで、`const RenderWorld&`からカリングとコマンドの構築を行う |
| `ForwardRenderPass::Build`は並べ替えキーを書くだけ。`ShadowPass`にはBuildがない | 各パスがBuild（カリング・コマンドの構築・キー）→Sort（並べ替え・バッチ化）→Recordを中で持つ |
| `IRenderPass`（設計上はBuild・Sort・Record・ClearFrame） | `Execute`だけの契約にし、段階はパスに任せる |
| パスのメンバ（`m_batches`など）と`DX12Backend`の作業配列を、ビュー・カスケードをまたいで使い回す | パスのビューごとの作業データとして持つ |
| Forwardは64ビットのキー、Shadowは`RenderItem`をたどる比較で並べ替える | どちらも128ビットの`SortKey`の基数ソートで並べ替え、キーの一致だけでバッチ化する |
| `GetMaterialPipeline`が記録中にPSOを作る、`BindMaterial`が記録中にMaterial定数を初回転送する | Frame Setupで解決し、記録中は読むだけ |
| `AllocateDrawData`がバッチごとに先頭から確保する | 記録器ごとに64KBのブロックをmutexの中で予約し、そこから切り出す |
| `DX12Frames`がCommandListを1本だけ持つ | CommandListとAllocatorのプールと、記録範囲ごとの記録器に分ける |
| パスの記録が状態遷移とクリアを行い、描画先が状態を追跡する | パス間のリストでレンダースレッドが行う |
| `CollectVisible`が`mutable`な作業配列とStaticのキャッシュを書き換える | 作業配列はパスに移し、再パックはFrame Setupで行う |

## 今後の検討事項

- **Material定数の常駐**：Materialごとにフレームの資源スロット数分のGPUバッファを持ち、変更時だけ書き換える。毎フレームの転送をなくせる。Material数とUploadの量を計測して判断する。
- **パスのジョブの遅れ**：パスの`Execute`が`HelpWait`の途中で無関係なジョブ（Mainのジョブなど）を拾うと、そのパスの完了が遅れる。キュー待機時間とTimelineで計測し、目立つ場合はJobSystemに依存関係を足して、段階を中で待たない形にする。
- **MainとRenderのジョブの優先度**：Mainのフレーム N+1 のジョブとRenderのフレーム N のジョブが同じキューに並ぶ。[JobSystemの今後の検討事項](../JobSystem.md#今後の検討事項)と合わせて判断する。
- **分割の閾値**：範囲の大きさ、分割しない件数の閾値、記録範囲あたりのバッチ数は計測で決める。
- **ProjectSettingsへの移行**：CommandListの初期本数など、描画の容量の設定は、ProjectSettingsを作る段階で可変にする。
- **Async Compute**：SSGIまで作ってGPU時間が足りないときに検討する。 [RenderGraph](RenderGraph.md#async-computeを入れるとき)

## 関連

- [JobSystemの設計](../JobSystem.md)
- [レンダースレッドの設計](RenderThread.md)
- [RenderPass](../RenderPass.md)
- [RenderWorldとカリング](RenderWorld.md)
- [Profiler](../Profiler.md)
- [ECSのProcessの並列実行](../ECS.md#processの並列実行)
