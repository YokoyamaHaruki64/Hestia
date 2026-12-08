# RenderPass
---
Engine内部の描画段階を `Build → Sort → Record` に分け、各段階で受け渡すデータを定義する。初版は既存のForward描画をこの構成へ移し、同じスレッドとCommandListで実行する。

ECS の `PreRender` は Transform、Camera、MeshRenderer の順に実行する。Transform が World 行列を確定し、Camera がゲーム描画の視点を設定し、MeshRenderer が `RenderData` を提出する。Graphics はフレームの提出列と、描画するビューのカメラ定数を Backend に渡す。

[Graphics の実装仕様](../Implementation/Graphics/README.md) ・ [MaterialShader](./MaterialShader.md)

Game ビューに追加するスクリーンスペース UI の描画順と座標変換は [UI システム](UI/README.md#描画) に定める。

## Camera

ゲーム描画は有効な Camera Entity 1 台を使う。`CameraComponent` は描画用の `view` と `proj` を保持する。`CameraProcess` は Transform の World 位置と回転から、カメラの拡縮を除いた View を計算する。View、Projection、World 位置を `CameraConstants` にまとめ、クリアモードと一緒に `GraphicsSystem::SetGameCamera` へ渡す。Graphics はゲームの描画サイズに合わせた Projection を持つ `CameraConstants` を Backend に渡す。

Scene は CameraComponent の有無と Transform を保存する。起動 Scene の Camera は従来の固定視点と同じ位置・向きで置く。Camera のない Scene のゲーム描画には Graphics が保持している最後のカメラ定数を使う。Editor の Scene ビューは `SceneWindow` の位置・回転と描画サイズから作ったカメラ定数を使う。 [SceneWindow](Editor/SceneWindow.md#カメラと入力)

Camera による空の設定、System Texture の割り当て、不透明と透明の間に空を記録する順序は [SkyDome](SkyDome.md) に定める。

## カメラ定数と Shader の接続

フレームで共有する時刻と、ビューごとに切り替えるカメラ定数を別の CBV にする。CPU 側の定数型、共通 HLSL、DX12 の Root Signature を次のレジスタに揃える。 [共通 HLSL](../../BuiltinAssets/Shaders/Common.hlsl) ・ [Root Signature](../../Engine/Source/Graphics/DX12Pipelines.cpp)

| レジスタ | バッファ | 内容と単位 |
| --- | --- | --- |
| `b0` | `PerFrameBuffer` | フレームで共有する `time` |
| `b1` | `PerObjectBuffer` | Object ごとの `world` |
| `b2` | Material の定数バッファ | Material ごとの Property |
| `b3` | `CameraBuffer` | ビューごとの `view`、`proj`、`cameraPos` |

Backend はフレームの `time` を一度書く。描画ビューの一覧に沿って、フレームの Upload 領域へカメラ定数を書き込む。各定数は 256 バイト境界に置き、`Record` の直前に対応する GPU アドレスを `b3` へ設定する。各 Pass は同じビューの CPU 側の `CameraConstants` も参照できる。記録済みの描画が参照する定数は、メインと切り離し先の描画を含むフレーム Fence の完了まで保持する。 [フレーム資源の管理](../../Engine/Source/Graphics/DX12Frames.cpp)

## 描画提出とビューごとの記録

そのフレームの World から描画提出を一度集める。Backend は表示状態と描画先の準備結果から描画ビューの一覧を作る。各要素はビューの識別子、カメラ定数、クリアモードを持つ。一覧が空なら提出を破棄し、表示可能な Editor パネルの記録へ進む。Editor なしの構成では Game ビューを対象とする。 [Editor の描画サイクル](Editor.md#描画サイクル)

現行の Forward の `Build`／`Sort` はビューに依存しないため、フレームに一度だけ実行する。`Record` は表示中のビューごとに呼び、対応する Color、Depth、Viewport、Scissor とカメラ定数を先に設定する。提出・コマンド列・バッチ列はすべてのビューの記録が済むまで保持する。同じフレームの Upload 領域や Descriptor の書き込み位置は、先に記録したビューの参照を保持したまま使い進める。

### ビューの描画先

`DX12Presentation` の `DX12ViewTarget` に、Color と Depth の資源、RTV／DSV のインデックス、Viewport、Scissor、Color の現在のリソース状態をまとめる。`DX12Presentation` はこの構造体をビューの識別子で参照できる配列に保持する。Editor 構成では、描画済み Color を ImGui に渡す SRV のハンドルも対応する描画先に置く。SwapChain と BackBuffer は `DX12Presentation` がウィンドウの出力先として管理する。

既存の `CreateTargets` と `BeginDraw` に対象の `DX12ViewTarget` を渡し、描画先の生成、クリア、バインドを共用する。ビューごとのカメラ定数はフレーム資源に確保し、描画済み Color を ImGui に渡す SRV は Editor のヒープに作る。 [Scene の描画先とリサイズ](Editor/SceneWindow.md#描画先とリサイズ)

## IRenderPass
---
**役割**

Engine側の論理的な描画段階を表す。Shader内のPassは、描画コマンドが選択するパイプラインの定義として扱う。

```cpp
class IRenderPass
{
public:
    virtual ~IRenderPass() = default;
    virtual void Build(std::span<const RenderData> submissions,
        const DX12Resources& resources) = 0;
    virtual void Sort() = 0;
    virtual void Record(std::span<const RenderData> submissions,
        const RenderPassRecordContext& context) = 0;
};
```

**処理順**

| 段階 | 入力と成果物 |
| --- | --- |
| Build | 固定された提出列を読み、対象を選別して解決済みの `DrawCommand` 列を作る。Sort Keyもこの時点で一度生成する |
| Sort | Passの規則でコマンド列を並べ替え、同じDrawで記録できる範囲を `DrawBatch` として確定する |
| Record | 確定した範囲を読み、PSO、定数、Descriptor、必要なインスタンスデータを設定し、CommandListへ記録する |

**所有・参照**

`DX12Backend` がフレームの提出列とPassの実体を所有する。各Passは作業用のコマンド列・バッチ列を持ち、フレームの記録が済んだら借用参照を捨てて配列の容量を再利用する。CPU AssetはAssetSystem、GPU資源はBackend内の所有者が保持する。Recordが転送したGPUデータはフレームのFence完了まで保持する。

初版のContextは同一スレッド内の借用参照で構成する。Job分割を導入する段階では、Buildの部分出力、Record範囲、記録先の貸出、Materialなどの描画入力を固定する契約を追加する。

## DrawCommandとDrawBatch
---
**役割**

`DrawCommand` は各Pass共通のBuild出力で、SubMeshとShader Passの組を一件表す。Sort Key、解決済みDXMesh、Material、MaterialShader、SubMesh番号、Shader Pass番号、元の提出番号を保持する。World行列や色は提出番号で参照する。Mesh提出を使わないPassも自身のRecordを実行できる。

`DrawBatch` はソート済みのコマンド列に対する開始位置と件数を持つ。通常描画も件数1の範囲とし、バッチ化は実際の描画状態が一致することを確認して行う。Sort Keyは並び順の決定に使い、キーの表現はRecordの契約に含めない。

## ForwardRenderPass
---
**役割**

提出1件につきGPU Meshを一度解決し、SubMeshとForward Shader Passの組に展開する。描画はOpaque、Masked、Transparentの順で記録する。

- OpaqueとMaskedはShaderとPass番号、Material、DXMesh、SubMeshの順にソートする。同値の場合は提出番号を使う。初版のキーはタプルで保持する。
- 同じShader Pass、Material、DXMesh、SubMeshを使う連続コマンドを、Shaderがインスタンシングに対応するときだけまとめる。連続Upload領域に収まる単位として、1 Drawは最大1024インスタンスとする。
- Transparentは提出順を維持し、コマンドごとに記録する。
- インスタンシング用Shaderには、範囲内の提出からWorld行列と色を詰めたBufferを渡す。通常のShaderは提出のWorld行列をObject定数に使う。

フレーム開始・終了、Fence、CommandListの送信とPresentはDX12Backend側の責務とする。
