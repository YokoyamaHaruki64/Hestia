# RenderPass
---
描画データは、メインスレッドの書き込み → レンダースレッドの Frame Setup → 各パスの `Build → Sort → Record` の順で処理する。パスはビューごとにジョブで実行し、記録したCommandListをレンダースレッドが Submit で並べて送る。

この文書は、すべてのパスに共通する契約と、カリングから記録までの流れを定める。パスの一覧と順番、GBuffer・Lighting・画面の効果の中身は[Hybrid Rendering Pipeline](Graphics/HybridPipeline.md)、バリアと画面用のテクスチャは[RenderGraph](Graphics/RenderGraph.md)に定める。

ECS の `PreRender` は Transform、Camera、MeshRenderer の順に実行する。Transform が World 行列を確定し、Camera がゲーム描画の視点を設定し、MeshRenderer が Dynamic のうち変わった物体を描画用の配列へ書く。Static は変化したときだけ差分を同期する。Graphics はフレームの提出と、描画するビューのカメラ定数を Backend に渡す。 [RenderWorldとカリング](Graphics/RenderWorld.md)

Dynamic は、World 行列、ワールド AABB、Mesh と Material の Handle、上書き値を、受け渡し枠の配列（`RenderObjects`）の自分の行に持つ。行の値はフレームをまたいで残り、変わった分だけを書き直す。UI は `UIDrawItem` として別の列に毎フレームコピーする。Material や Mesh の実体は AssetSystem が所有し、記録が終わるまで有効とする。 [Dynamic列](Graphics/RenderWorld.md#dynamic列行に残し変わった分だけ書く)

Frame Setup で `DX12Backend` が、`RenderWorld` に枠の配列を渡す。配列は展開せず、各パスの Build が、可視の行だけ GPU Mesh と SubMesh の Slot に対応する Material を引く。空または範囲外の Slot は代替 Material へつなぐ。Build は Shader Pass の `RenderType` に従って自分の Command を集める。UI パスは UI の列を直接記録する。

| 型 | 1 件の単位 | 保持するデータ |
| --- | --- | --- |
| `RenderItem` | 解決済み SubMesh | GPU Mesh、SubMesh 番号、Material、World 行列への参照（`world`）、インスタンスの値 |
| `DrawCommand` | `RenderItem` と Shader Pass の組 | `RenderItem` の添字、`MaterialShaderPass` への非所有ポインタ、Sort Key |
| `DrawBatch` | ソート済みの 1 Draw 分 | Command 列上の開始位置と件数 |

[Graphics のコードの案内](../Implementation/Graphics/README.md) ・ [MaterialShader](./MaterialShader.md)

Game ビューに追加するスクリーンスペース UI の描画順と座標変換は [UI システム](UI/README.md#描画) に定める。

## Camera

ゲーム描画は有効なCamera Entity 1台を使う。複数ある場合は最後に処理されたCameraを採用する。2台以上のカメラが必要になったら、先にRenderTextureとカメラの出力先指定を設計する。Componentの`Camera`は透視投影の縦FOV、Near、Far、影の描画距離、クリアモードと背景Materialを保持する。Graphicsはゲームカメラを`CameraSubmission`の形で組み立てて返し、ゲーム描画先への自動提出とEditorが同じ組み立てを使う。 [レンダースレッドのカメラ入力](Graphics/RenderThread.md#入出力モデルeditor依存の撤去)`CameraProcess` は Transform の World 位置と回転から、カメラの拡縮を除いた View を計算する。`CameraConstants` は View、Projection、World 位置に加え、CPU の影計算に使う World 回転、投影パラメータと影の描画距離を持つ。Game ビューでは Graphics が現在の描画サイズから Aspect を設定し、同じ投影パラメータから Projection を作り直す。

Scene は Camera Component の設定と Transform を保存する。起動 Scene の Camera は従来の固定視点と同じ位置・向きで置く。Camera のない Scene のゲーム描画には Graphics が保持している最後のカメラ定数を使う。Editor の Scene ビューは `SceneWindow` の位置・回転と描画サイズから作ったカメラ定数を使う。 [SceneWindow](Editor/SceneWindow.md#カメラと入力)

Cameraの背景Material（既定は空を描く`Default_Sky.material`）と、不透明と透明の間に背景を記録する順序は[SkyDome](SkyDome.md)に定める。

## カメラ定数と Shader の接続

フレームで共有する時刻と、ビューごとに切り替えるカメラ定数を別の CBV にする。CPU 側の定数型、共通 HLSL、DX12 の Root Signature を次のレジスタに揃える。描画と Compute で同じ Root Signature を使う。 [共通 HLSL](../../BuiltinAssets/Shaders/Core.hlsl) ・ [Root Signature](../../Engine/Source/Graphics/DX12Pipelines.cpp)

| レジスタ | バッファ | 内容と単位 |
| --- | --- | --- |
| `b0` | `PerFrameBuffer` | フレームで共有する`time` |
| `b1` | `CameraBuffer` | ビューごとの行列（今と前フレームの ViewProjection、逆行列を含む）、カメラの位置、環境色、背景色、画面の大きさ、前フレームの画面があるか |
| `b2` | `LightBuffer` | ビューごとの平行光と [Shadow Map の投影](ShadowMap.md#ライトの提出とビューの定数) |
| `b3` | `PerMaterial` | `Properties` の値と Texture の SRV インデックス。`.matsh` は Material ごと、`.scrsh` は効果ごと |
| `b5` | `DrawConstants` | 32 ビット定数 8 個。UI の `mainImageIndex`、CS の書き込み先の UAV の番号 |
| `b6` | `ShadingModelBuffer` | `.litsh` の `Properties` の値 |
| `b7` | `TextureBuffer` | Pass ごとの、画面用のテクスチャの名前から SRV の番号を引く表 |
| `t0` | `Instances` | Draw の各インスタンスの World 行列と個体別の値（`StructuredBuffer`） |
| `t1` | `_HestiaPreviousWorlds` | 前フレームの World 行列。GBuffer の Pass だけが使う |

`b4` は廃止済みの番号で、使うと読み込みエラーになる。

Backend はフレームの `time` を一度書く。描画ビューの一覧に沿って、ビューごとの値を `CameraShaderConstants` としてフレームの Upload 領域へ書き込む。各定数は 256 バイト境界に置き、各リストの最初に対応する GPU アドレスを `b1` へ設定する。各 Pass は同じビューの CPU 側の `CameraConstants` も参照できる。記録済みの描画が参照する定数は、メインと切り離し先の描画を含むフレーム Fence の完了まで保持する。 [フレーム資源の管理](../../Engine/Source/Graphics/DX12Frames.cpp)

## 描画提出とビューごとの記録

そのフレームの World から描画提出を一度集める。Backend は表示状態と描画先の準備結果から描画ビューの一覧を作る。各要素はビューの識別子、カメラ定数、クリアモードを持つ。一覧が空なら提出を破棄し、表示可能な Editor パネルの記録へ進む。Editor なしの構成では Game ビューを対象とする。 [Editor の描画サイクル](Editor.md#描画サイクル)

各パスは、ビューごとに `IRenderPass::Execute` でカリングから記録までを行う。カメラ定数とライト定数は Frame Setup でビューごとに書き、パスはその GPU アドレスと、宣言した描画先、Viewport、Scissor を自分のリストに設定する。ビューの中の順は `RenderPipeline` が決め、パスの前の状態遷移とクリアは `RenderGraph` が記録する。提出は、すべてのビューの記録が済むまで保持する。 [結合とバリア](Graphics/ParallelRender.md#結合とバリア)

### ビューの描画先

`DX12Presentation` が、`RenderTarget` をキーにして、ビューごとの `ViewTextures` を持つ。`ViewTextures` は、そのビューが使う画面用のテクスチャを、色も深度も Shadow Map も名前でまとめて持つ。大きさと使い方が決まると実体を作り、パスは宣言した名前で受け取る。 [ビューのテクスチャの表](Graphics/RenderGraph.md#ビューのテクスチャの表)

描き終わった画面は `FinalColor` に入る。Editor の表示、BackBuffer へのコピーは、この名前の今の画像を使う。ImGui に渡す SRV は Editor のヒープに作る。SwapChain と BackBuffer も `DX12Presentation` が管理する。 [Scene の描画先とリサイズ](Editor/SceneWindow.md#描画先とリサイズ)

## IRenderPass
---
**役割**

Engine側の論理的な描画段階を表す。Shader内のPassは、描画コマンドが選択するパイプラインの定義として扱う。パスはジョブの中で実行され、ビュー×パスごとに並列に動く。並列に実行するときの共有の規則は[並列描画](Graphics/ParallelRender.md#共有して読むだけのものとジョブ単位で持つもの)に定める。

```cpp
class IRenderPass
{
public:
    explicit IRenderPass(RenderPassDesc desc);
    virtual ~IRenderPass() = default;

    const RenderPassDesc& GetDesc() const;

    /// @return このビューに描くものがない: false。Passを並べず、テクスチャも作らない
    virtual bool IsUsed(const RenderView& view) const;

    /// @brief 全ビューで共通の準備と、ビューごとの作業データの用意をする。Frame Setupで1回呼ばれる
    virtual void Prepare(const PassExecuteContext& context);

    /// @brief 1ビュー分を準備して記録する。ジョブの中で呼ばれる
    /// @param viewIndex context.viewsの添字。パスはビューごとの作業データをこの添字で選ぶ
    /// @param node 使う画像と値
    /// @note 読むのはcontextだけ、書くのは自分のビューごとの作業データとoutputだけ。
    /// 中で分割したジョブはHelpWaitで待ち、戻る時点で全作業を終える
    virtual void Execute(const PassExecuteContext& context, std::uint32_t viewIndex, const GraphPass& node,
        PassOutput& output) = 0;
};
```

- **読み書きするテクスチャは、`RenderPassDesc`で宣言する。**コンストラクタで渡し、作った後は変えない。描画先もバリアもこの宣言から決まるので、宣言と違うテクスチャは使えない。
- **パスのオブジェクトは種類ごとに1つ**（Shadow、GBuffer、Lighting、Forward、UI）。`.scrsh`だけは、`Pass`の宣言ごとに`ComputePass`を1つ持つ。`RenderPipeline`が所有する。 [Passの並び](Graphics/RenderGraph.md#passの並び)
- **ビューは引数で渡す**。ビューごとにオブジェクトを作ると、全パスがビューの数だけ増えるため。同じパスの別ビューは同時に実行されるので、パスはビューごとの作業データを`std::vector<PerViewData>`のように添字で持つ。要素数はビュー数に合わせ、容量は残す。
- **段階の分け方はパスに任せる**。GBuffer・Forward・Shadowは中をBuild→Sort→Recordに分ける（下の「処理順」）。描画の少ないパス（UI、CSのパス）は分割せずに記録だけ行う。全パスに3段階の形を強制しない。
- **Shadowのカスケード**はShadowの`Execute`の中で分ける。ライトの準備を共有したうえで、カスケード0〜3を分割ジョブにして`HelpWait`する。オブジェクトが多い場合は、各カスケードのRecordもバッチ列の範囲でさらに分割する。出力のCommandListはカスケードの順、カスケードの中は範囲の順に並べる。
- **パスは状態遷移とクリアを記録しない**。描画先の設定と描画だけを記録する。遷移とクリアは、`Execute`の前に`RenderGraph`が記録する。
- パスの中で分割したジョブは`HelpWait`で待ち、`Execute`が戻った時点で中の全作業を終える。分割ジョブの数は、実行時に実際の件数を見て決める。件数が閾値以下の段階は分割せずにその場で処理する。

### PassExecuteContextとPassOutput

| 型 | 中身 |
| --- | --- |
| `PassExecuteContext`（読むだけ） | `const RenderWorld&`、ビューの計画（`RenderView`：Camera・Lightの定数とそのアドレス、背景）、`.litsh`のCSと値の一覧（`ShadingModel`）、UIの提出、解決済みのPSO（`DX12Pipelines`）、`DX12Resources`・`DX12Descriptors`、`DX12Frames`（記録器の貸し出し、転送済みのMaterialのアドレスなど、スレッドセーフな操作だけに使う）、統計を数えるかと影の項目名 |
| `GraphPass`（読むだけ） | 宣言した名前が指す画像、画面用のテクスチャの番号の表のアドレス、`.scrsh`の値、パスのGPU区間の添字 |
| `PassOutput`（そのジョブだけが書く） | 記録済みのCommandListの並び、記録中のリスト（続くCSのパスも同じリストを使う）、描画件数とカリング件数の項目の列（`PassStatsEntry`）、段階ごとのCPU時間 |

[IRenderPass.h](../../Engine/Include/Graphics/IRenderPass.h)

カリングで集めた結果は、`DrawList`（`VisibleSet`、バッチ、範囲ごとの収集先）にまとめる。GBufferとForwardはビューごとに1つ、Shadowはカスケードごとに1つ持つ。

**処理順**

| 段階 | 入力と成果物 |
| --- | --- |
| Build | `RenderWorld::CullFrustum`でビューの視錐台をカリングし、自分の`RenderType`の可視SubMeshを`VisibleSet`（`RenderItem`・`DrawCommand`）に集める。並べ替えのキーも一緒に付ける。件数が多いときは登録の範囲に分けて集め、範囲の順に結合する |
| Sort | Passの規則でコマンド列を並べ替え、同じDrawで記録できる範囲を `DrawBatch` として確定する |
| Record | 確定した範囲を読み、PSO、定数、Descriptor、インスタンスデータを設定し、CommandListへ記録する。PSOとMaterial定数はFrame Setupで解決済みで、記録中は読むだけ。バッチが多いときはバッチ列の範囲に分けて記録する |

**所有・参照**

`RenderPipeline` がパスの実体を、`DX12Backend` がジョブごとの `PassOutput` を所有する。収集結果など各パスの作業データは、パスがビューごとに持ち、容量をフレームをまたいで残す。UI の提出（`UIDrawItem`）は受け渡し枠が値で持ち、全ビューの記録が終わるまで保持する。

CPU Asset は AssetSystem、GPU 資源は Backend 内の所有者が保持する。Record が転送した GPU データはフレームの Fence 完了まで保持する。

## DrawCommandとDrawBatch
---
**役割**

`DrawCommand` は各パスの Build で `CullFrustum` が追加する。1 つの `RenderItem` を複数の Shader Pass が使う場合は、各 Command が同じ添字を持つ。World 行列は `RenderItem::world` が指す、受け渡し枠か Static の配列から読む。

`DrawBatch` はソート済みのコマンド列に対する開始位置と件数を持つ。通常描画も件数1の範囲とし、不透明と影では、Sort Key が等しい連続した Command をバッチにまとめる。キーには Shader・Pass・Mesh・SubMesh・Material の番号がそのまま入っているので、個別の比較は要らない。Record はバッチ先頭の `RenderItem` から描画状態を取得する。

## パスの一覧

| パス | 集めるもの | 描画先と中身 |
| --- | --- | --- |
| `ShadowPass` | `RenderType = ShadowCaster` | カスケードごとの深度。 [Shadow Map](ShadowMap.md) |
| `GBufferPass` | `RenderType = GBuffer` | 材質とモーションベクター。 [GBuffer](Graphics/HybridPipeline.md#gbuffer) |
| `LightingPass` | なし | ShadingModelごとにCSを1回実行する。 [Lighting](Graphics/HybridPipeline.md#lighting) |
| `ForwardRenderPass` | `RenderType = Forward` | 不透明、背景、半透明（下の節） |
| `ComputePass` | なし | `.scrsh`の`Pass`1つ。 [ScreenEffectShader](Graphics/ScreenEffectShader.md) |
| `UIRenderPass` | UIの提出 | `FinalColor`へ重ねる。 [UI](UI/README.md#描画) |

`GBufferPass`は不透明だけを描き、並べ替えとバッチの作り方はForwardの不透明と同じにする。Drawごとに、`t0`の`Instances`に加えて、前フレームのWorld行列を`t1`に設定する。

## ForwardRenderPass
---
**役割**

ForwardはビューごとにBuildで自分のCommandを、不透明と透明の2列に分けて集める。各ビューの`Record`は`RenderQueue`が`2500`以下のバッチ、背景（クリアモードが`Material`のときの背景Material）、`2501`以上のバッチの順に記録する。背景の記録は`ForwardRenderPass`内の関数で行い、独立したPassのクラスは持たない。 [SkyDome](SkyDome.md#描画順と深度)

- 不透明（`RenderQueue`が`2500`以下）は、`RenderQueue`、Shader、Pass、Mesh、SubMesh、Material の順に並べる。Shader（PSO）の切り替えを減らし、同じ描画状態を隣に集めるため。キーの割り当ては[Sort](Graphics/ParallelRender.md#sort)に定める。
- キーが同じ連続コマンドを1 Drawにまとめる。連続Upload領域に収まる単位として、1 Drawは最大1024インスタンスとする。
- 透明（`2501`以上）は、同じ`RenderQueue`の中を奥から手前へ並べ、各Commandを1件ずつ記録する。奥行きはAABBの中心で求めるため、大きい物や交差する物の前後は正しくならないことがある。
- Record はバッチごとに、範囲内の World 行列とインスタンスの値を詰めた領域を `t0` の `Instances` に設定する。

フレーム開始・終了、Fence、CommandListの送信とPresentはDX12Backend側の責務とする。
