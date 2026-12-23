# Graphicsの処理・構造

[全体索引](../README.md) / [型](Types.md) / [MaterialShader と Forward 描画](MaterialShader.md)

根拠: [GraphicsSystem.cpp](../../../Engine/Source/Graphics/GraphicsSystem.cpp)、[DX12Backend.cpp](../../../Engine/Source/Graphics/DX12Backend.cpp)

## 所有と初期化

GraphicsSystem は unique_ptr で DX12Backend を所有し、RenderData の queue、Renderer context、View／Projection と適用済みのゲーム描画サイズを保持する。UI Renderer の context は Submit 時に型に応じてコピーし、描画記録後に解放する。単一 instance を接続し、初期化・資源登録・描画・終了は同じスレッドで行う。null HWND と二重初期化は契約違反（`assert`）、クライアント領域が空の場合とD3D12／DXGIの初期化の失敗は`Logger::Fatal`で終了する。初期 View は単位行列、Projection は初期描画サイズの左手系正射影（near 0.1、far 100）。Engine は通常更新前に GameWindow またはクライアントの寸法を `GraphicsSystem::ResizeScreen` に渡す。Editor のメイン BackBuffer は描画開始時にクライアント実寸へ合わせる。Scene の描画サイズ変更と BackBuffer の再作成はいずれも GPU の完了を待つ。 [起動モードと描画領域](../../Design/Editor.md#起動モードと描画領域)

BackendはDevice、Direct Queue、SwapChain、二つのFrameContext、描画先、depth、descriptor heap、RootSignature、PSO cache、定数Buffer、GPU Asset Storage、転送の記録先（1つのCommandListとフレーム数分のAllocator）、Fenceを管理する。RTV/DSVは各64、Shader-Visible SRVヒープは65,536。TextureはBindlessで、MaterialはSRVインデックスを定数に持つ。

## CPU AssetからGPUへ

MeshはStream別Vertex Bufferとindex Bufferに変換する。TextureはRGBA8画素をUpload Resourceへコピーし、同じDirect Queueへ転送命令を積む。CPU AssetとGPU StorageはAssetHandleのindex/generationを共有する。無効・不一致・重複Handle、不正なMeshやpitchはfalseとなる。D3D12の資源生成・転送の失敗とDescriptorの上限超過は`CheckDX12Result`／`Logger::Fatal`で終了する。 [DX12Support.h](../../../Engine/Include/Graphics/DX12Support.h)

レンダースレッドはGraphicsと外部初期化（EditorのImGui）の直後、AssetDB・ECS・起動Sceneの読み込みより前に起動する。MeshとTextureの転送はすべてコマンドとしてフレーム先頭で消化し、コピー命令は1つのCommandListへ記録だけを行う。記録した転送は`DX12Backend::RenderFrame`の先頭で、描画より先に1回の`ExecuteCommandLists`と`Signal`で送信する。Allocatorはフレーム数分を順に使い、前回の送信のFence完了を待ってから再利用する。 [DX12Resources.cpp](../../../Engine/Source/Graphics/DX12Resources.cpp)

転送用ResourceはWaitingResourceとして送信のFence値と共に保持し、Updateで完了したものから解放する。APIが戻る前に入力画素はUpload Resourceへコピーされるため、Loaderの一時画像をGPU完了まで保持する必要はない。

## フレームと描画

Dynamicは、`BeginRenderObjects`で借りた受け渡し枠の配列（`RenderObjects`）へ、変わった物体だけが自分の`renderId`の行を書く。描けない物体の行は空にする。行数の上限は設けない。レンダースレッドは可視の行だけを解決し、GPU Meshが未登録の行は飛ばす。 [GraphicsSystem.h](../../../Engine/Include/Graphics/GraphicsSystem.h) ・ [RenderObjects.h](../../../Engine/Include/Graphics/RenderObjects.h)

RenderはUpdate → BeginDraw → Draw → EndDrawを呼ぶ。描画するものがないフレームはBeginDrawの前で終える。Fenceの待機、CommandListのReset・Close、Signal、Presentの失敗は`Logger::Fatal`で終了する。BeginDrawはフレーム資源を準備し、PerFrame定数を書き、共通の提出queueを解決する。Drawは登録したPassごとにBuild → Sort → Recordを実行する。Shader Passが要求する任意頂点Streamが欠ける場合は既定Bufferを使う。 [RenderPassの設計](../../Design/RenderPass.md)

描画記録で通常Drawが使うObject定数は、フレームごとのUploadページに追加する。Material定数とSRVテーブルはフレーム内の同じMaterialで共有する。提出キュー、Upload領域、Materialテーブルにはそれぞれ別の制約がある。 [定数とSRVの割り当て](MaterialShader.md)

EndDrawはscene colorをBackBufferへコピーし、状態遷移、コマンド実行、PresentとFenceの進行を行う。宣言された二つのscene colorだけから一般的なRenderGraphやポストエフェクト実装があると解釈しない。

## Shaderとの対応

`Common.hlsl` はFrame定数のb0、Camera定数のb1、五つのsamplerを宣言する。Light定数はb2、インスタンスの `Instances` は `t0` を使う。Compilerはb3にMaterialのProperty宣言を生成する。Pass用PSOでは要求Streamに応じたInput Layoutを作る。 [Shaderの実装仕様](MaterialShader.md)

FinalizeはGPU待機後にBufferのmap、GPU Storage、転送待ち、Context等を解放する。GPU待機の失敗は`Logger::Fatal`で終了する。Forward描画の確認範囲は[検証記録](MaterialShader.md#検証記録)を参照。
