# RenderPass
---
描画データは、メインスレッドの書き込み → レンダースレッドの Frame Setup → 各パスの `Build → Sort → Record` の順で処理する。パスはビューごとにジョブで実行し、記録したCommandListをレンダースレッドが Submit で並べて送る。

この文書は、今のForwardだけの構成を定める。GBuffer、Lighting、ポストプロセスを足した構成は[Hybrid Rendering Pipeline](Graphics/HybridPipeline.md)に定め、実装した段階から順にこの文書へ反映する。

ECS の `PreRender` は Transform、Camera、MeshRenderer の順に実行する。Transform が World 行列を確定し、Camera がゲーム描画の視点を設定し、MeshRenderer が Dynamic のうち変わった物体を描画用の配列へ書く。Static は変化したときだけ差分を同期する。Graphics はフレームの提出と、描画するビューのカメラ定数を Backend に渡す。 [RenderWorldとカリング](Graphics/RenderWorld.md)

Dynamic は、World 行列、ワールド AABB、Mesh と Material の Handle、上書き値を、受け渡し枠の配列（`RenderObjects`）の自分の行に持つ。行の値はフレームをまたいで残り、変わった分だけを書き直す。UI は `UIDrawItem` として別の列に毎フレームコピーする。Material や Mesh の実体は AssetSystem が所有し、記録が終わるまで有効とする。 [Dynamic列](Graphics/RenderWorld.md#dynamic列行に残し変わった分だけ書く)

Frame Setup で `DX12Backend` が、`RenderWorld` に枠の配列を渡す。配列は展開せず、各パスの Build が、可視の行だけ GPU Mesh と SubMesh の Slot に対応する Material を引く。空または範囲外の Slot は代替 Material へつなぐ。Build は Shader Pass の `RenderType` に従って自分の Command を集める。UI パスは UI の列を直接記録する。

| 型 | 1 件の単位 | 保持するデータ |
| --- | --- | --- |
| `RenderItem` | 解決済み SubMesh | GPU Mesh、SubMesh 番号、Material、World 行列への参照（`world`）、インスタンスの値 |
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

- **パスのオブジェクトは種類ごとに1つ**（Shadow、Forward、UI。GBuffer、Lighting、ポストプロセスも同じ契約で足す）。`.scrsh`の効果だけは、`Pass`の宣言ごとに1つ持つ（[RenderGraphの型](Graphics/RenderGraph.md#型)）。`DX12Backend`が所有する。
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
| Build | `RenderWorld::CullFrustum`でビューの視錐台をカリングし、自分の`RenderType`の可視SubMeshを`VisibleSet`（`RenderItem`・`DrawCommand`）に集める。並べ替えのキーも一緒に付ける。件数が多いときは登録の範囲に分けて集め、範囲の順に結合する |
| Sort | Passの規則でコマンド列を並べ替え、同じDrawで記録できる範囲を `DrawBatch` として確定する |
| Record | 確定した範囲を読み、PSO、定数、Descriptor、インスタンスデータを設定し、CommandListへ記録する。PSOとMaterial定数はFrame Setupで解決済みで、記録中は読むだけ。バッチが多いときはバッチ列の範囲に分けて記録する |

**所有・参照**

`DX12Backend` がパスの実体と、ビュー×パスごとの `PassOutput` を所有する。収集結果（`VisibleSet`）、バッチ、範囲ごとの出力など各パスの作業データは、パスがビューごとに持ち、容量をフレームをまたいで残す。UI Renderer の型消去 context は GraphicsSystem が提出時にコピーし、全ビューの記録が終わるまで保持する。

CPU Asset は AssetSystem、GPU 資源は Backend 内の所有者が保持する。Record が転送した GPU データはフレームの Fence 完了まで保持する。

## DrawCommandとDrawBatch
---
**役割**

`DrawCommand` は各パスの Build で `CullFrustum` が追加する。1 つの `RenderItem` を複数の Shader Pass が使う場合は、各 Command が同じ添字を持つ。World 行列は `RenderItem::world` が指す、受け渡し枠か Static の配列から読む。

`DrawBatch` はソート済みのコマンド列に対する開始位置と件数を持つ。通常描画も件数1の範囲とし、不透明と影では、Sort Key が等しい連続した Command をバッチにまとめる。キーには Shader・Pass・Mesh・SubMesh・Material の番号がそのまま入っているので、個別の比較は要らない。Record はバッチ先頭の `RenderItem` から描画状態を取得する。

## ForwardRenderPass
---
**役割**

ForwardはビューごとにBuildで自分のCommandを、不透明と透明の2列に分けて集める。各ビューの`Record`は`RenderQueue`が`2500`以下のバッチ、背景（クリアモードが`Material`のときの背景Material）、`2501`以上のバッチの順に記録する。背景の記録は`ForwardRenderPass`内の関数で行い、独立したPassのクラスは持たない。 [SkyDome](SkyDome.md#描画順と深度)

- 不透明（`RenderQueue`が`2500`以下）は、`RenderQueue`、Shader、Pass、Mesh、SubMesh、Material の順に並べる。Shader（PSO）の切り替えを減らし、同じ描画状態を隣に集めるため。キーの割り当ては[Sort](Graphics/ParallelRender.md#sort)に定める。
- キーが同じ連続コマンドを1 Drawにまとめる。連続Upload領域に収まる単位として、1 Drawは最大1024インスタンスとする。
- 透明（`2501`以上）は、同じ`RenderQueue`の中を奥から手前へ並べ、各Commandを1件ずつ記録する。奥行きはAABBの中心で求めるため、大きい物や交差する物の前後は正しくならないことがある。
- Record はバッチごとに、範囲内の World 行列とインスタンスの値を詰めた領域を `t0` の `Instances` に設定する。

フレーム開始・終了、Fence、CommandListの送信とPresentはDX12Backend側の責務とする。
