# 並列描画の設計

> 状態：草案（未実装）。採用時に[RenderPass](../RenderPass.md)の`IRenderPass`、[RenderWorld](RenderWorld.md)の`CollectVisible`、[Profiler](../Profiler.md)のRender Threadの分類を、この文書に合わせて書き換える。

レンダースレッドの描画処理を、パス単位で[JobSystem](../JobSystem.md)のワーカーへ分担する。どのビューでも重いのはRecordで、パスごとに分離できるため、パスを並列に実行し、各パスの中もさらに分割する。

[全体設計](../../Architecture.md) ・ [設計方針](../../DesignPrinciples.md) ・ [レンダースレッドの設計](RenderThread.md) ・ [RenderPass](../RenderPass.md) ・ [RenderWorld](RenderWorld.md)

## 範囲と前提

- レンダースレッドとメインスレッドの境界（`RenderFramePacket`）は変えない。ワーカーはECSやGameの可変の状態を参照しない。
- GPUへの送信はDirect Queue 1本のまま行う。並列にするのはCPUでの準備と記録だけで、Copy QueueやAsync Computeは追加しない。
- Render Graphは導入しない。パスの順番とバリアは、レンダースレッドが手書きで決める。
- ImGuiのOverlayは、今のままレンダースレッドで最後に記録する。ImGuiのバックエンドはスレッドセーフではないため。

## フレームの流れ

```
レンダースレッド
 1. Frame Setup ：コマンドの消化、転送、共有して読むだけのデータの確定、計画の作成
 2. 発行        ：パス×ビューの数だけ AddBatch で IRenderPass::Execute を発行する
 3. 自分の分    ：最後の1件は自分で Execute を呼び、残りを Wait で待つ
 4. Submit      ：ビューごとにパスの順で、パス間のリストを挟んで CommandList を並べ、統計を合流して送信する
 5. Overlay     ：ImGui を記録し、Present する
```

- レンダースレッドは`Wait`だけを使い、`HelpWait`は使わない（[JobSystemの利用規則](../JobSystem.md#利用規則)）。代わりに1件を自分で処理して、待ちの間に何もしない時間を減らす。
- 各`Execute`の出力は、パスとビューで決まる位置に置く。ジョブが終わった順番は結果に影響しない。順番を守る必要があるのは、4のSubmitでの結合とバリアの組み込みだけである。

## IRenderPass

```cpp
class IRenderPass
{
public:
    virtual ~IRenderPass() = default;

    /// @brief 1ビュー分を準備して記録する。ジョブの中で呼ばれる
    /// @param viewIndex 計画のビューの添字。パスはビューごとの作業データをこの添字で選ぶ
    /// @note 読むのはcontextだけ、書くのは自分の作業データとoutputだけ。中で待つときはHelpWaitを使う
    virtual void Execute(const PassExecuteContext& context, std::uint32_t viewIndex, PassOutput& output) = 0;
};
```

- **パスのオブジェクトは種類ごとに1つ**（Shadow、Forward、UI。将来のGBuffer、Lighting、ポストプロセスも同じ契約で足す）。`DX12Backend`が所有する。
- **ビューは引数で渡す**。ビューごとにオブジェクトを作ると、全パスがビューの数だけ増えるため。同じパスの別ビューは同時に実行されるので、パスはビューごとの作業データを`std::vector<PerViewData>`のように添字で持つ。要素数はFrame Setupでビュー数に合わせ、容量は残す。
- **段階の分け方はパスに任せる**。Forward・Shadowは中をBuild（カリングとコマンドの構築）→Sort（並べ替えとバッチ化）→Recordに分ける。描画の少ないパス（UIなど）は分割せずに記録だけ行う。全パスに3段階の形を強制しない。
- **Shadowのカスケード**はShadowの`Execute`の中で分ける。ライトの準備を共有したうえで、カスケード0〜3を分割ジョブにして`HelpWait`する。オブジェクトが多い場合は、各カスケードのRecordもバッチ列の範囲でさらに分割する。出力のCommandListはカスケードの順、カスケードの中は範囲の順に並べる。
- パスの中で分割したジョブを`HelpWait`で待つのは、パスの`Execute`が戻った時点で中の全作業が終わっていることを保証するためである。分割ジョブの数は、実行時に実際の件数を見て決める。件数が閾値以下の段階は分割せずにその場で処理する。

### PassExecuteContextとPassOutput

| 型 | 中身 |
| --- | --- |
| `PassExecuteContext`（読むだけ） | `RenderWorldView`、計画（ビューごとのCamera・Lightの定数のアドレス、描画先、ShadowのライトのVP）、解決済みのPSOとMaterialのアドレス、`DX12Resources`・`DX12Descriptors`、CommandListのプールとInstanceデータの確保器（どちらもスレッドセーフな操作だけを公開する）、Timestampの添字の範囲 |
| `PassOutput`（そのジョブだけが書く） | 記録済みのCommandListの並び、描画件数とカリング件数の木（下の「計測」）、段階ごとのCPU時間、GPUの区間 |

## 共有して読むだけのものと、ジョブ単位で持つもの

規則は2つだけとする。

- **共有して読むだけのもの**は、Frame Setupでレンダースレッドが確定させ、パスのジョブの実行中は誰も書かない。
- **ジョブ単位で持つもの**は、そのジョブだけが書く。Submitでレンダースレッドがパスの順に集める。

| 分類 | 対象 |
| --- | --- |
| 共有して読むだけ（Frame Setupで確定） | PSO（足りないものはここで作る）、Material定数とそのアドレス（ここで転送する）、Mesh・Texture・Descriptor、Camera・Lightの定数、`RenderWorld`の登録データ（Staticの再パックもここで済ませる）、計画（パスの一覧と順番、描画先、バリア、Timestampの割り当て） |
| ジョブ単位（パスのビューごとの作業データ） | 収集結果（行列・`RenderItem`・`DrawCommand`）、範囲ごとの出力バッファ、バッチ列、段階ごとの時間、描画件数 |
| ジョブ単位（記録ごと） | プールから借りたCommandList、予約したInstanceデータの領域 |
| レンダースレッドだけが書く | Frame Setupでの上記の確定、Submitでのパス間のリストの記録、描画先の状態の追跡、統計の提出、`ExecuteCommandLists` |

### RenderWorldView

`RenderWorld`は、StaticとDynamicのSoAを配列ごとのポインタと件数にまとめた読み取り専用のビューを渡す。パスはこのビューのAABB配列を範囲で区切ってカリングする。

```cpp
struct RenderWorldView
{
    StaticView statics;     // AABB(SoA)・Mesh・Material・World行列・パック済みInstance・件数
    DynamicView dynamics;   // AABB(SoA)・Mesh・Materialの範囲・World行列・上書き値・件数
};
```

`RenderWorld`を書き換えるのはFrame Setupだけとする。今の`CollectVisible`が収集中に行っている2つの書き換えは、次のように移す。

- **見える添字の作業配列**（`m_visibleIndices`）：`RenderWorld`には持たせず、パスの作業データに置く。
- **Staticの再パック**（`m_staticSubMeshCaches`）：MaterialのShaderが差し替えられたフレームだけ印を立て、Frame Setupで上書き値を持つStatic物体を見直して再パックする。差し替えのないフレームは何もしない。

### パス内の範囲ごとの出力

パスの中で分割したジョブは、**範囲（ジョブの番号）ごとのバッファ**に書く。スレッドごとのバッファにはしない。どのスレッドがどの範囲を実行するかは毎回変わるため、スレッド単位で集めると結合の順番が変わり、提出順で描く透明物の結果が変わってしまう。

- バッファはパスのビューごとの作業データとして`std::vector<std::vector<...>>`（範囲の番号ごと）で持つ。範囲iのジョブは要素iにだけ書くので、ロックは要らない。
- 結合は範囲の順に行う。
- 初期化は`Execute`の最初に行う。範囲の数を決めて各バッファを`clear()`し、容量は残す。

## 共通ユーティリティ

複数のパスが使う処理は、パスの中や基底クラスには置かず、描画の共通ユーティリティ（例：`Graphics/RenderPassUtility.h`の自由関数）にまとめる。Forward・Shadow・将来のGBufferが必要なものを呼ぶ。

| 処理 | 内容 |
| --- | --- |
| 範囲カリング | `RenderWorldView`を範囲に分け、範囲ごとのバッファへ見える物体とコマンドを書く |
| 範囲の結合 | 範囲ごとのバッファを範囲の順に1列へまとめる |
| 並列記録 | バッチ列を範囲に分け、範囲ごとにCommandListを借りて共通の状態を設定し、記録して`Close`する |

## Instanceデータの転送領域

各記録範囲は、Sortの後にバッチごとの必要量（「`stride` × 件数」を256バイト境界に揃えた値）を確定させてから、確保器にまとめて予約する。

- 確保器は、mutexの中でバッチごとの位置を決めて返す。1つのバッチは1MBのページをまたげないので、今の`AllocateDrawData`と同じく、収まらないバッチは次のページの先頭へ置く。ページの追加も同じロックの中で行う。
- ロックは記録範囲ごとに1回だけ取る。各範囲は、返された自分の位置にだけ書き込む。

## CommandListとAllocatorのプール

- `DX12Backend`の初期化で、`FrameContext`ごとにAllocatorとCommandListの組を指定した数だけ作る。フレームの途中で初めて作ると、作成のコストがそのフレームにだけ乗るためである。数は設定で渡し、既定は64本とする（数万オブジェクトでShadowのカスケードも分割して記録し、パスも増えていくことを見込んだ値）。将来はProjectSettingsで変えられるようにする。
- 記録範囲は、プールから組を1つ借りて記録し、`Close`する。取り出しはmutexで守る。
- 足りない場合は、同じロックの中でその場で組を足し、最初の1回だけWarningをログに出す。本数は描画の内容（ビュー数、分割数、パス数）で自然に変わる量のため、JobSystemの容量のようにFatalにはしない。DeviceのCommandListの作成はスレッドセーフなので、ワーカーから足してよい。
- フレームごとに使った本数の最大値をProfilerに出し、既定値の見直しに使う。1つのCommandListを複数のスレッドから同時に記録せず、1つのAllocatorに記録中のリストを複数関連付けない。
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

- 状態遷移とクリアは、パスの記録から外して**パス間のリスト**に記録する。今の`ShadowPass::BeginView`・`EndView`、`DX12Presentation::BeginDraw`が行っている遷移とクリアがこれに当たる。描画先の設定・Viewport・Scissorは、各パスのリストが自分で行う。
- 描画先の状態の追跡（`DXRenderTarget`の`colorState`・`depthState`）は、パス間のリストを記録するレンダースレッドだけが更新する。記録を並列にすると、記録の順に状態を書き換える今の方式は成り立たないため。
- 同じ状態で描くパスの中の分割境界には、バリアを足さない。

## 計測

### Render Thread（レンダースレッドの時間）

レンダースレッドの仕事が「準備・発行・待機・結合」になるため、Breakdownの分類を置き換える。

| カテゴリ | 対象 |
| --- | --- |
| `Frame Setup` | コマンドの消化、転送、PSOとMaterialの解決、ビューの設定、計画 |
| `Own Pass` | レンダースレッドが自分で処理したパス |
| `Submit` | パス間のリストの記録、統計の合流、`ExecuteCommandLists` |
| `Overlay Render` | 今のまま |
| `Others` | 今のまま |
| `Pass Wait`（待機） | パスのジョブの完了待ち |
| `GPU Wait`（待機） | 今のまま |

`workMs`は「合計 − 末尾の待機区間（`GPU Wait`）」のままとする。`Pass Wait`はフレームの完成までの経路にあるため`workMs`に含め、OverviewのRender Workと推定FPSの意味を保つ。

### Render Passes（全スレッドの合計）

新しいBreakdownのグラフとして、`Build`・`Sort`・`Record`の積み上げ棒を足す。各パスは段階ごとのCPU時間（分割ジョブの分は範囲ごとに測って合計する）を`PassOutput`に書き、Submitでレンダーフレームへ提出する。どのパスが重いかは、ワーカーのTimelineとHierarchyのジョブ名（パス名）で見る。

### 描画件数とカリング件数

各パスは件数を`PassOutput`のローカルな木に足すだけにする。Submitで、レンダースレッドがパスの順に`HE_PROFILE_RENDER_STATS`のScopeを開き直して件数を提出する（Camera→LightShadow→Cascade、Forward、UI）。Profiler側のAPIも、Scene・GameのStatsオーバーレイも変えない。

### GPU計測

- Timestampの添字の範囲を、パスとビューごとに計画の段階で割り当てる。各リストの先頭と末尾で記録し、入れ子の区間はそのリストの中で閉じる。
- 区間の親子関係（ビュー→Shadow→カスケード）は、Submitで計画から組み立てる。
- フレーム全体の区間（添字0と1）は、最初のリストの先頭と最後のリストの末尾で記録する。同じキュー上のTimestampなので、リストをまたいでも比べられる。

## 今の実装からの変更点

| 今の実装 | 変更後 |
| --- | --- |
| `DX12Backend::RecordView`が`CollectVisible`を呼び、カリングとコマンドの構築をパスの外で行う | パスの`Execute`の中のBuildで、`RenderWorldView`からカリングとコマンドの構築を行う |
| `ForwardRenderPass::Build`は並べ替えキーを書くだけ。`ShadowPass`にはBuildがない | 各パスがBuild（カリング・コマンドの構築・キー）→Sort（並べ替え・バッチ化）→Recordを中で持つ |
| `IRenderPass`（設計上はBuild・Sort・Record・ClearFrame） | `Execute`だけの契約にし、段階はパスに任せる |
| パスのメンバ（`m_batches`など）と`DX12Backend`の作業配列を、ビュー・カスケードをまたいで使い回す | パスのビューごとの作業データとして持つ |
| `GetMaterialPipeline`が記録中にPSOを作る、`BindMaterial`が記録中にMaterial定数を初回転送する | Frame Setupで解決し、記録中は読むだけ |
| `AllocateDrawData`がバッチごとに先頭から確保する | 記録範囲ごとにバッチのサイズの列を渡し、mutexの中で一度に予約する |
| `DX12Frames`がCommandListを1本だけ持つ | CommandListとAllocatorのプールと、記録範囲ごとの記録器に分ける |
| パスの記録が状態遷移とクリアを行い、描画先が状態を追跡する | パス間のリストでレンダースレッドが行う |
| `CollectVisible`が`mutable`な作業配列とStaticのキャッシュを書き換える | 作業配列はパスに移し、再パックはFrame Setupで行う |

## 今後の検討事項

- **Material定数の常駐**：Materialごとにフレームの資源スロット数分のGPUバッファを持ち、変更時だけ書き換える。毎フレームの転送をなくせる。Material数とUploadの量を計測して判断する。
- **パスのジョブの遅れ**：パスの`Execute`が`HelpWait`の途中で無関係なジョブ（Mainのジョブなど）を拾うと、そのパスの完了が遅れる。キュー待機時間とTimelineで計測し、目立つ場合はJobSystemに依存関係を足して、段階を中で待たない形にする。
- **MainとRenderのジョブの優先度**：Mainのフレーム N+1 のジョブとRenderのフレーム N のジョブが同じキューに並ぶ。[JobSystemの今後の検討事項](../JobSystem.md#今後の検討事項)と合わせて判断する。
- **分割の閾値**：範囲の大きさ、分割しない件数の閾値、記録範囲あたりのバッチ数は計測で決める。
- **ProjectSettingsへの移行**：CommandListの初期本数など、描画の容量の設定は、ProjectSettingsを作る段階で可変にする。
- **Render Graph**：パスの増減やリソースの状態の手動管理が負担になった時点で検討する。

## 関連

- [JobSystemの設計](../JobSystem.md)
- [レンダースレッドの設計](RenderThread.md)
- [RenderPass](../RenderPass.md)
- [RenderWorldとカリング](RenderWorld.md)
- [Profiler](../Profiler.md)
- [ECSのProcessの並列実行](../ECS.md#processの並列実行)
