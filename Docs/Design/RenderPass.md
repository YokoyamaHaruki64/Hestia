# RenderPass
---
描画データは、メインスレッドの提出 → レンダースレッドの Frame Setup（`ResolveSubmissions`）→ 各パスの `Build → Sort → Record` の順で処理する。パスはビューごとにジョブで実行し、記録したCommandListをレンダースレッドが Submit で並べて送る。

ECS の `PreRender` は Transform、Camera、MeshRenderer の順に実行する。Transform が World 行列を確定し、Camera がゲーム描画の視点を設定し、MeshRenderer が Dynamic の提出を書く。Static は変化したときだけ差分を同期する。Graphics はフレームの提出と、描画するビューのカメラ定数を Backend に渡す。 [RenderWorldとカリング](Graphics/RenderWorld.md)

Dynamic の提出は World 行列、ワールド AABB、Mesh 参照、Material Slot 配列、上書き値をフレームの区画へコピーする。UI は `UIDrawItem` として別の列にコピーする。Material や Mesh の実体は AssetSystem から借用し、記録が終わるまで有効とする。

Frame Setup で `DX12Backend` が Dynamic の提出を一度だけ解決し、`RenderWorld` へ展開する。GPU Mesh を引き、SubMesh の Slot に対応する Material を取得する。空または範囲外の Slot は代替 Material へつなぐ。各パスの Build が、Shader Pass の `RenderType` に従って自分の Command を集める。UI パスは UI の列を直接記録する。

| 型 | 1 件の単位 | 保持するデータ |
| --- | --- | --- |
| `RenderItem` | 解決済み SubMesh | GPU Mesh、SubMesh 番号、Material、`VisibleSet` の行列の添字（`objectIndex`）、インスタンスの値 |
| `DrawCommand` | `RenderItem` と Shader Pass の組 | `RenderItem` の添字、`MaterialShaderPass` への非所有ポインタ、Sort Key |
| `DrawBatch` | ソート済みの 1 Draw 分 | Command 列上の開始位置と件数 |

[Graphics の実装仕様](../Implementation/Graphics/README.md) ・ [MaterialShader](./MaterialShader.md)

Game ビューに追加するスクリーンスペース UI の描画順と座標変換は [UI システム](UI/README.md#描画) に定める。

## Camera

ゲーム描画は有効なCamera Entity 1台を使う。複数ある場合は最後に処理されたCameraを採用する。2台以上のカメラが必要になったら、先にRenderTextureとカメラの出力先指定を設計する。Componentの`Camera`は透視投影の縦FOV、Near、Far、影の描画距離、クリアモードと背景Materialを保持する。Graphicsはゲームカメラを`CameraSubmission`の形で組み立てて返し、ゲーム描画先への自動提出とEditorが同じ組み立てを使う。 [レンダースレッドのカメラ入力](Graphics/RenderThread.md#入出力モデルeditor依存の撤去)`CameraProcess` は Transform の World 位置と回転から、カメラの拡縮を除いた View を計算する。`CameraConstants` は View、Projection、World 位置に加え、CPU の影計算に使う World 回転、投影パラメータと影の描画距離を持つ。Game ビューでは Graphics が現在の描画サイズから Aspect を設定し、同じ投影パラメータから Projection を作り直す。

Scene は Camera Component の設定と Transform を保存する。起動 Scene の Camera は従来の固定視点と同じ位置・向きで置く。Camera のない Scene のゲーム描画には Graphics が保持している最後のカメラ定数を使う。Editor の Scene ビューは `SceneWindow` の位置・回転と描画サイズから作ったカメラ定数を使う。 [SceneWindow](Editor/SceneWindow.md#カメラと入力)

Cameraの背景Material（既定は空を描く`Default_Sky.material`）と、不透明と透明の間に背景を記録する順序は[SkyDome](SkyDome.md)に定める。

## カメラ定数と Shader の接続

フレームで共有する時刻と、ビューごとに切り替えるカメラ定数を別の CBV にする。CPU 側の定数型、共通 HLSL、DX12 の Root Signature を次のレジスタに揃える。 [共通 HLSL](../../BuiltinAssets/Shaders/Common.hlsl) ・ [Root Signature](../../Engine/Source/Graphics/DX12Pipelines.cpp)

| レジスタ | バッファ | 内容と単位 |
| --- | --- | --- |
| `b0` | `PerFrameBuffer` | フレームで共有する`time` |
| `b1` | `CameraBuffer` | ビューごとの `view`、`proj`、`cameraPos` |
| `b2` | `LightBuffer` | ビューごとの平行光と [Shadow Map の投影](ShadowMap.md#ライトの提出とビューの定数) |
| `b3` | `PerMaterial` | Material ごとの Property と Texture の SRV インデックス |
| `b5` | `DrawConstants` | Draw ごとの 32 ビット定数 4 個。UI の `mainImageIndex` |
| `t0` | `Instances` | Draw の各インスタンスの World 行列と個体別の値（`StructuredBuffer`） |

Backend はフレームの `time` を一度書く。描画ビューの一覧に沿って、View、Projection、World 位置を `CameraShaderConstants` としてフレームの Upload 領域へ書き込む。各定数は 256 バイト境界に置き、`Record` の直前に対応する GPU アドレスを `b1` へ設定する。各 Pass は同じビューの CPU 側の `CameraConstants` も参照できる。記録済みの描画が参照する定数は、メインと切り離し先の描画を含むフレーム Fence の完了まで保持する。 [フレーム資源の管理](../../Engine/Source/Graphics/DX12Frames.cpp)

## 描画提出とビューごとの記録

そのフレームの World から描画提出を一度集める。Backend は表示状態と描画先の準備結果から描画ビューの一覧を作る。各要素はビューの識別子、カメラ定数、クリアモードを持つ。一覧が空なら提出を破棄し、表示可能な Editor パネルの記録へ進む。Editor なしの構成では Game ビューを対象とする。 [Editor の描画サイクル](Editor.md#描画サイクル)

各パスは、ビューごとに `IRenderPass::Execute` でカリングから記録までを行う。カメラ定数とライト定数は Frame Setup でビューごとに書き、パスはその GPU アドレスと、ビューの Color、Depth、Viewport、Scissor を自分のリストに設定する。ビューの中の順（[Shadow Map](ShadowMap.md)、Forward、UI）と、パス間の状態遷移・クリアは、レンダースレッドが Submit で並べる。提出は、すべてのビューの記録が済むまで保持する。 [結合とバリア](Graphics/ParallelRender.md#結合とバリア)

### ビューの描画先

`DX12Presentation` の `DX12ViewTarget` に、Color と Depth の資源、RTV／DSV のインデックス、Viewport、Scissor、Color の現在のリソース状態をまとめる。`DX12Presentation` はこの構造体をビューの識別子で参照できる配列に保持する。Editor 構成では、描画済み Color を ImGui に渡す SRV のハンドルも対応する描画先に置く。SwapChain と BackBuffer は `DX12Presentation` がウィンドウの出力先として管理する。

既存の `CreateTargets` と `BeginDraw` に対象の `DX12ViewTarget` を渡し、描画先の生成、クリア、バインドを共用する。ビューごとのカメラ定数はフレーム資源に確保し、描画済み Color を ImGui に渡す SRV は Editor のヒープに作る。 [Scene の描画先とリサイズ](Editor/SceneWindow.md#描画先とリサイズ)

## IRenderPass
---
**役割**

Engine側の論理的な描画段階を表す。Shader内のPassは、描画コマンドが選択するパイプラインの定義として扱う。パスはジョブの中で実行され、ビュー×パスごとに並列に動く。並列に実行するときの共有の規則は[並列描画](Graphics/ParallelRender.md#共有して読むだけのものとジョブ単位で持つもの)に定める。

```cpp
class IRenderPass
{
public:
    virtual ~IRenderPass() = default;

    /// @brief 1ビュー分を準備して記録する。ジョブの中で呼ばれる
    /// @param viewIndex context.viewsの添字。パスはビューごとの作業データをこの添字で選ぶ
    /// @note 読むのはcontextだけ、書くのは自分のビューごとの作業データとoutputだけ。
    /// 中で分割したジョブはHelpWaitで待ち、戻る時点で全作業を終える
    virtual void Execute(const PassExecuteContext& context, std::uint32_t viewIndex, PassOutput& output) = 0;
};
```

- **パスのオブジェクトは種類ごとに1つ**（Shadow、Forward、UI。将来のGBuffer、Lighting、ポストプロセスも同じ契約で足す）。`DX12Backend`が所有する。
- **ビューは引数で渡す**。ビューごとにオブジェクトを作ると、全パスがビューの数だけ増えるため。同じパスの別ビューは同時に実行されるので、パスはビューごとの作業データを`std::vector<PerViewData>`のように添字で持つ。要素数はビュー数に合わせ、容量は残す。
- **段階の分け方はパスに任せる**。Forward・Shadowは中をBuild→Sort→Recordに分ける（下の「処理順」）。描画の少ないパス（UIなど）は分割せずに記録だけ行う。全パスに3段階の形を強制しない。
- **Shadowのカスケード**はShadowの`Execute`の中で分ける。ライトの準備を共有したうえで、カスケード0〜3を分割ジョブにして`HelpWait`する。オブジェクトが多い場合は、各カスケードのRecordもバッチ列の範囲でさらに分割する。出力のCommandListはカスケードの順、カスケードの中は範囲の順に並べる。
- **パスは状態遷移とクリアを記録しない**。描画先の設定と描画だけを記録し、遷移とクリアはパス間でレンダースレッドが行う。
- パスの中で分割したジョブは`HelpWait`で待ち、`Execute`が戻った時点で中の全作業を終える。分割ジョブの数は、実行時に実際の件数を見て決める。件数が閾値以下の段階は分割せずにその場で処理する。

### PassExecuteContextとPassOutput

| 型 | 中身 |
| --- | --- |
| `PassExecuteContext`（読むだけ） | `const RenderWorld&`、ビューの計画（`RenderView`：Camera・Lightの定数のアドレス、描画先、ShadowのライトのVP、影を描くか、Shadowの GPU 区間の添字）、解決済みのPSO（`DX12Pipelines`）、`DX12Resources`・`DX12Descriptors`、`DX12Frames`（記録器の貸し出し、転送済みのMaterialのアドレス、GPU区間の予約など、スレッドセーフな操作だけに使う）、統計を数えるかと影の項目名 |
| `PassOutput`（そのジョブだけが書く） | 記録済みのCommandListの並び、描画件数とカリング件数の項目の列（`PassStatsEntry`）、段階ごとのCPU時間 |

[IRenderPass.h](../../Engine/Include/Graphics/IRenderPass.h)

**処理順**

| 段階 | 入力と成果物 |
| --- | --- |
| Build | `RenderWorld::CollectVisible`でビューの視錐台をカリングし、自分の`RenderType`の可視SubMeshを`VisibleSet`（行列・`RenderItem`・`DrawCommand`）に集める。Forwardは描画順に使う Sort Key を書く。件数が多いときは登録の範囲に分けて集め、範囲の順に結合する |
| Sort | Passの規則でコマンド列を並べ替え、同じDrawで記録できる範囲を `DrawBatch` として確定する |
| Record | 確定した範囲を読み、PSO、定数、Descriptor、インスタンスデータを設定し、CommandListへ記録する。PSOとMaterial定数はFrame Setupで解決済みで、記録中は読むだけ。バッチが多いときはバッチ列の範囲に分けて記録する |

**所有・参照**

`DX12Backend` がパスの実体と、ビュー×パスごとの `PassOutput` を所有する。収集結果（`VisibleSet`）、バッチ、範囲ごとの出力など各パスの作業データは、パスがビューごとに持ち、容量をフレームをまたいで残す。UI Renderer の型消去 context は GraphicsSystem が提出時にコピーし、全ビューの記録が終わるまで保持する。

CPU Asset は AssetSystem、GPU 資源は Backend 内の所有者が保持する。Record が転送した GPU データはフレームの Fence 完了まで保持する。

## DrawCommandとDrawBatch
---
**役割**

`DrawCommand` は各パスの Build で `CollectVisible` が追加する。1 つの `RenderItem` を複数の Shader Pass が使う場合は、各 Command が同じ添字を持つ。World 行列は `RenderItem` の `objectIndex` から `VisibleSet::worldMatrices` を参照して取得する。

`DrawBatch` はソート済みのコマンド列に対する開始位置と件数を持つ。通常描画も件数1の範囲とし、Forward のインスタンシングでは、Sort Key が等しい連続した Command について、Material、Mesh、SubMesh、Shader Pass の一致を確認してバッチ化する。Record はバッチ先頭の `RenderItem` から描画状態を取得する。

## ForwardRenderPass
---
**役割**

ForwardはビューごとにBuildで自分のCommandを1列集める。各ビューの`Record`は`RenderQueue`が`2500`以下のバッチ、背景（クリアモードが`Material`のときの背景Material）、`2501`以上のバッチの順に記録する。背景の記録は`ForwardRenderPass`内の関数で行い、独立したPassのクラスは持たない。 [SkyDome](SkyDome.md#描画順と深度)

- `Build` は 64 ビットの Sort Key の上位13ビットへ `RenderQueue` を格納する。`2500` 以下では残りの上位32ビットへ Material の Handle の index、下位19ビットへ Mesh・SubMesh・Shader Pass の比較用の値を格納する。キーが等しい場合は提出順で比較する。
- 同じShader Pass、Material、DXMesh、SubMeshを使う連続コマンドを、Shaderがインスタンシングに対応するときだけまとめる。連続Upload領域に収まる単位として、1 Drawは最大1024インスタンスとする。
- `2501` 以上ではキーの下位51ビットに Command の提出順を格納し、同じ Queue 内の順序を保つ。各 Command を1件ずつ記録する。
- Record はバッチごとに、範囲内の World 行列とインスタンスの値を詰めた領域を `t0` の `Instances` に設定する。Sort は `sortKey` の基数ソートで、同じキーは集めた順を保つ。 [Sort](Graphics/ParallelRender.md#sort)

フレーム開始・終了、Fence、CommandListの送信とPresentはDX12Backend側の責務とする。
