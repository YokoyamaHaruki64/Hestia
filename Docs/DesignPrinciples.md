# 設計方針と判断基準

設計や実装で判断に迷ったときに立ち戻るHestia全体のコア設計方針を定める。全体構成は[全体設計](Architecture.md)、未決事項は[未決事項](OpenDecisions.md)を参照する。

## 共通

- **責務と依存の一方向性**：下位Systemは上位の用途やUIを知らない。公開APIは呼び出し側が必要とする最小限に絞る。
- **所有・寿命・破棄順の明示**：所有者と非所有参照を明確に分け、終了時は参照側→所有側の順で解放する。
- **段階的導入と実測前提**：最適化や並列化は推測で行わず、計測結果と機能要件に基づき検証可能な単位で段階的に導入する。

## DLL境界・GameRuntime

- **相互非リンク**：`Application.exe`、`Engine.dll`、`Game.dll`は相互にリンクせず、不透明Handleと非所有の関数テーブルで接続する。
- **境界型とFacadeの分離**：Engine内部型とDLL境界で共有する型は`Hestia`に置き、Script向けの操作Facadeは`HestiaGame`に分離する。

## ECS

- **連続配置とHandle参照**：ComponentはArchetype / Chunkの連続配列で保持し、長期参照は`EntityHandle`を使う。Componentポインタの借用は構造変更のない区間に限る。
- **構造変更の遅延反映**：Process実行中のEntity生成・Component構成変更・破棄は予約に留め、走査後またはフレーム末尾の同期点でまとめて反映する。

## Asset

- **CPUとGPUの所有分離**：CPU Assetは`AssetSystem`、GPU資源は`GraphicsSystem`側が所有し、型付きHandle（Index / Generation）で対応させる。
- **不変実体のポインタ運用と将来のアンロード**：`Finalize()`までアドレスが不変な実体は解決済みポインタで直接運用する。将来、個別アンロードを導入する際は、状態管理とGPU完了待ちによる遅延破棄で対応する。

## Graphics

- **依存の向き**：GraphicsはEditor・ImGui・ゲーム固有概念を知らない。Editor側が`GraphicsSystem`の汎用口（オフスクリーンビュー管理・Presentコマンド投入）を使う。
- **入力と出力の分離**：用途名（Editor / Game）ではなく、カメラの入力と出力先（RenderTarget / 将来のRenderTexture）、および`SetPresentTarget`と`IOverlayHook`の組み合わせで描画を組み立てる。
- **参照解決の境界**：メインスレッドはGUID・名前・Scene設定等の参照をCPU Asset（不変ポインタ）まで解決して渡し、GPUオブジェクト（`DXMesh`・`DXTexture`・`DXMaterial`・Bindless移行後はSRVインデックス）への最終解決はレンダースレッドで行う。
- **スレッド境界と出力系統**：スレッド境界は`GraphicsSystem`（メインスレッド窓口）と`DX12Backend`（レンダースレッド専有）の間に置く。Direct QueueとメインSwapChainは1系統に統一し、RenderDoc / PIXでの1フレーム計測とフレームペーシングの単純さを優先する（別Queueの追加はCopy Queueなどハードウェアエンジンが異なる用途に限る）。
- **可変データと同期（`Flush()`）**：描画中に変わり得るデータ（Material等）はレンダースレッド専有のスナップショットで同期し、メイン側の可変実体を直接読まない。`Flush()`はリサイズ・終了・ウィンドウ構造変更などの低頻度イベント専用とし、通常フレームでは呼ばない。
- **最低要件と段階刷新**：[最低デバイス要件](Design/SystemRequirements.md)（Feature Level 12_0・Shader Model 6.6・Resource Binding Tier 3・SSE4.2）を基準に、Phase 1（レンダースレッド分離）→Phase 2（Bindless）→Phase 3（`RenderWorld` SoA＋カリング）→Phase 4（必要時のCopy Queue）の順で進める。

## Editor

- **利用側としての徹頭徹尾**：Editorは`Engine`・`GraphicsSystem`・ECS・`AssetSystem`の利用側に徹し、下位SystemへEditor固有の型や分岐を持ち込まない。
- **コマンドによる遅延反映**：Worldを変更する操作はコマンド経由で記録し、パネル走査が終わった同期点でまとめて反映する。
- **外部ライブラリの無改造統合**：ImGui本体などの外部ライブラリは原則無改造のまま維持し、コールバック差し替えやラッパーでエンジンへ統合する。

## 関連リンク

- [全体設計](Architecture.md)
- [未決事項](OpenDecisions.md)
- [最低デバイス要件](Design/SystemRequirements.md)
- [レンダースレッドの設計](Design/Graphics/RenderThread.md)
- [Bindless移行の設計](Design/Graphics/Bindless.md)
- [RenderWorldとカリングの設計](Design/Graphics/RenderWorld.md)
- [自由定義InstancedStructと自動インスタンシングの設計](Design/Graphics/InstancedStruct.md)
- [ECSの設計](Design/ECS.md)
- [AssetSystemの設計](Design/AssetSystem.md)
- [Editorの設計](Design/Editor.md)
