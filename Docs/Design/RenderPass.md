# RenderPass
---
描画データは `Submit → ResolveSubmissions → Build → Sort → Record` の順で処理する。提出と記録は同じスレッドで進め、描画はフレームの CommandList に記録する。

ECS の `PreRender` は Transform、Camera、MeshRenderer の順に実行する。Transform が World 行列を確定し、Camera がゲーム描画の視点を設定し、MeshRenderer が `RenderData` を提出する。Graphics はフレームの提出列と、描画するビューのカメラ定数を Backend に渡す。

`Submit` は World 行列、インスタンス色、Mesh 参照、Material Slot 配列、Renderer 種類と型消去 context を提出として保持する。Material Slot 配列は提出時にコピーする。UI context は Submit 内でフレーム領域へコピーし、描画記録が終わるまで保持する。Material や Mesh の実体は AssetSystem から借用し、記録が終わるまで有効とする。

`PreRender` の後、`DX12Backend` が提出を一度だけ解決する。GPU Mesh を引き、SubMesh の Slot に対応する Material と MaterialShader を取得する。空または範囲外の Slot は代替 Material へつなぐ。Mesh Renderer は Shader Pass の `RenderType` に従い、UI Renderer は Shader の全 Pass を UI 描画パスへ振り分ける。

| 型 | 1 件の単位 | 保持するデータ |
| --- | --- | --- |
| `RenderData` | Renderer からの提出 | World 行列、インスタンス色、Mesh 参照、Material Slot 配列、Renderer 種類、型消去 context |
| `RenderObjectData` | 描画対象の Renderer | World 行列、インスタンス色、Renderer 種類、context |
| `RenderItem` | 解決済み SubMesh | GPU Mesh、SubMesh 番号、Material、MaterialShader、`RenderObjectData` の添字 |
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

現行の Forward の `Build`／`Sort` はビューに依存しないため、フレームに一度だけ実行する。表示中のビューごとにカメラ定数とライト定数を設定し、[Shadow Map](ShadowMap.md) を記録する。その後にビューの Color、Depth、Viewport、Scissor を設定し、Forward と UI の `Record` を呼ぶ。提出・コマンド列・バッチ列はすべてのビューの記録が済むまで保持する。同じフレームの Upload 領域や Descriptor の書き込み位置は、先に記録したビューの参照を保持したまま使い進める。

### ビューの描画先

`DX12Presentation` の `DX12ViewTarget` に、Color と Depth の資源、RTV／DSV のインデックス、Viewport、Scissor、Color の現在のリソース状態をまとめる。`DX12Presentation` はこの構造体をビューの識別子で参照できる配列に保持する。Editor 構成では、描画済み Color を ImGui に渡す SRV のハンドルも対応する描画先に置く。SwapChain と BackBuffer は `DX12Presentation` がウィンドウの出力先として管理する。

既存の `CreateTargets` と `BeginDraw` に対象の `DX12ViewTarget` を渡し、描画先の生成、クリア、バインドを共用する。ビューごとのカメラ定数はフレーム資源に確保し、描画済み Color を ImGui に渡す SRV は Editor のヒープに作る。 [Scene の描画先とリサイズ](Editor/SceneWindow.md#描画先とリサイズ)

## IRenderPass
---
> [並列描画](Graphics/ParallelRender.md#irenderpass)の草案では、この契約を`Execute`だけに置き換え、Build・Sort・Recordの分け方を各パスに任せる。採用時にこの節を書き換える。

**役割**

Engine側の論理的な描画段階を表す。Shader内のPassは、描画コマンドが選択するパイプラインの定義として扱う。

```cpp
class IRenderPass
{
public:
    virtual ~IRenderPass() = default;
    virtual void Build(std::span<DrawCommand> commands, std::span<const RenderItem> items,
        std::span<const RenderObjectData> objects) = 0;
    virtual void Sort(std::span<DrawCommand> commands, std::span<const RenderItem> items) = 0;
    virtual void Record(std::span<const DrawCommand> commands, const RenderPassRecordContext& context) = 0;
    virtual void ClearFrame() = 0;
};
```

**処理順**

| 段階 | 入力と成果物 |
| --- | --- |
| Build | パスに振り分け済みの `DrawCommand` 列を処理し、描画順に使う Sort Key を生成する。UI Pass は Renderer の context から Priority を読む |
| Sort | Passの規則でコマンド列を並べ替え、同じDrawで記録できる範囲を `DrawBatch` として確定する |
| Record | 確定した範囲を読み、PSO、定数、Descriptor、必要なインスタンスデータを設定し、CommandListへ記録する |

**所有・参照**

`DX12Backend` がフレーム内で共有する `RenderObjectData` と `RenderItem` の配列、Pass の実体、および Pass ごとの Command 列を所有する。Pass と Command 列を同じ添字で対応させ、`ResolveSubmissions` で振り分ける。`Build` と `Sort` は対象の Command 列を更新し、`Record` はソート済みの列を読み取る。バッチなど各 Pass が生成する作業データは Pass が所有する。UI Renderer の型消去 context は GraphicsSystem が提出時にコピーし、全ビューの Record が終わるまで保持する。各ビューは [Shadow Pass](ShadowMap.md) の深度を記録した後に、ビューの描画先を設定して Forward と UI を記録する。

全ビューの記録が終わったら配列をクリアし、確保済みの容量を再利用する。CPU Asset は AssetSystem、GPU 資源は Backend 内の所有者が保持する。Record が転送した GPU データはフレームの Fence 完了まで保持する。

初版のContextは同一スレッド内の借用参照で構成する。Job分割を導入する段階では、Buildの部分出力、Record範囲、記録先の貸出、Materialなどの描画入力を固定する契約を追加する。

## DrawCommandとDrawBatch
---
**役割**

`DrawCommand` は Backend の解決段階で追加する。1 つの `RenderItem` を複数の Shader Pass が使う場合は、各 Command が同じ添字を持つ。World 行列、色、Renderer 種類と context は `RenderItem` から `RenderObjectData` を参照して取得する。

`DrawBatch` はソート済みのコマンド列に対する開始位置と件数を持つ。通常描画も件数1の範囲とし、Forward のインスタンシングでは、Sort Key が等しい連続した Command について、Material、Mesh、SubMesh、Shader Pass の一致を確認してバッチ化する。Record はバッチ先頭の `RenderItem` から描画状態を取得する。

## ForwardRenderPass
---
**役割**

ForwardはBackendからCommandを1列受け取る。各ビューの`Record`は`RenderQueue`が`2500`以下のバッチ、背景（クリアモードが`Material`のときの背景Material）、`2501`以上のバッチの順に記録する。背景の記録は`ForwardRenderPass`内の関数で行い、独立したPassのクラスは持たない。 [SkyDome](SkyDome.md#描画順と深度)

- `Build` は 64 ビットの Sort Key の上位13ビットへ `RenderQueue` を格納する。`2500` 以下では残りの上位32ビットへ Material の Handle の index、下位19ビットへ Mesh・SubMesh・Shader Pass の比較用の値を格納する。キーが等しい場合は提出順で比較する。
- 同じShader Pass、Material、DXMesh、SubMeshを使う連続コマンドを、Shaderがインスタンシングに対応するときだけまとめる。連続Upload領域に収まる単位として、1 Drawは最大1024インスタンスとする。
- `2501` 以上ではキーの下位51ビットに Command の提出順を格納し、同じ Queue 内の順序を保つ。各 Command を1件ずつ記録する。
- インスタンシング用 Shader には、範囲内の `RenderObjectData` から World 行列と色を詰めた Buffer を渡す。通常の Shader は `RenderObjectData` の World 行列を Object 定数に使う。

フレーム開始・終了、Fence、CommandListの送信とPresentはDX12Backend側の責務とする。
