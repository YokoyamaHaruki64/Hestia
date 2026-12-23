# 未決事項

実装に着手する前に、決定内容を `Docs/Design/` の正本へ反映する。

| 分野 | 決めること |
| --- | --- |
| Editor | 編集対象、パネル構成、ゲーム入力の抑止規則を決める。UI 基盤とレイアウトの保存は [Editor の設計](Design/Editor.md) に定める |
| Game から Application への操作 | FPS 設定や終了要求など、用途に応じた公開範囲と API を決める |
| Game 向けサブシステム | Audio、Physics の利用ケースと公開操作を決める |
| Input の拡張 | ゲームパッドと操作割り当ての公開範囲を決める。キーボードとマウスは [InputSystem の設計](Design/InputSystem.md) に定める |
| Asset の拡張 | GameからのMaterial作成と、Property操作の公開範囲を決める。GameからMaterialのShaderを差し替える操作は認める。Scriptに見えるFacadeのAPIは型別にし、DLLのテーブルでは値を`MaterialPropertyValue`（variant）のまま渡す。個別アンロード時のHandleとCPU／GPU資源の寿命は、Assetのアンロードを導入する時点で、`AssetStorage`の`generation`の更新、GPU側のMaterialとPSOキャッシュの削除経路、Fenceの完了を待つ遅延解放を合わせて入れる。[Asset Facade](Design/Asset/AssetFacade.md)・[アンロードの段階導入](DesignPrinciples.md#asset) |
| 描画の拡張 | Async Compute、SSAO、点光源、ざらついた面のSSRの導入を、GPU時間の計測とゲームの要件から決める。GBufferからポストプロセスまでの構成は[Hybrid Rendering Pipeline](Design/Graphics/HybridPipeline.md)、バリアとテクスチャの管理は[RenderGraph](Design/Graphics/RenderGraph.md)に定める。パス単位の並列描画（Recordの分割を含む）は [並列描画](Design/Graphics/ParallelRender.md) に定め、Material定数の常駐・分割の閾値などはその今後の検討事項に挙げる。初期 Pass は [RenderPass](Design/RenderPass.md) に定める |
| JobSystem の拡張 | ジョブ間の依存関係、優先度、`HelpWait`での対象ジョブの優先実行、MainとRenderが同時に使う場合のスケジューリングを、計測結果と利用側の設計から決める。初版は [JobSystem](Design/JobSystem.md) に定め、候補は[今後の検討事項](Design/JobSystem.md#今後の検討事項)に挙げる |
| ProjectSettings | [Sceneの起動設定](Design/SceneSystem.md#起動scene)を移す段階で、設定ファイルの形式と読み込む境界を決める。ShadingModelの値は先に`ProjectSettings/Lighting.yaml`へ保存する（[LightingShader](Design/Graphics/LightingShader.md#properties)）。配布物での置き場所はその実装時に決める |
| Script の増分ビルド | `GameSetup.generated.cpp` が全 Script の生成ヘッダーを取り込むため、1つのヘッダーを変更するたびに全 Script のヘッダーを再解析する。Script 数が増えた段階で増分ビルド時間を計測し、型登録コードの分割が必要か判断する。[Script 登録の設計](Design/GameRuntime/CppScript.md#生成物とscript登録) |
| Game.dll のホットリロード | 保存監視からの自動ビルド、Play 中の DLL 差し替えと実行状態の扱いを決める。Compile／Play 操作での差し替えは [Edit／Play](Design/EditorPlayMode.md) に定める。 [保存監視](Design/GameRuntime/CppScript.md#保存監視) |
| 描画インスタンスの色 | 現在 `MeshRenderer` が保持する InstanceColor の最終的な管理先と保存方法を決める。[MeshRenderer](Implementation/ECSProcess/MeshRenderer.md) |
| DLL の独立配布 | 別バージョンを接続する必要が生じた時点で ABI の検査と互換範囲を定める |

## 将来案：ECS 初期構成と Prefab

Prefabの初版は、Entityの親子関係、Component構成、選択したフィールドの初期値をYAMLに保存する。スナップショットの取得、YAML入出力、`EntitySnapshot::Instantiate` によるWorldへの展開は[Componentのシリアライズ](Design/Serialize/ComponentSerialization.md)に定める。Process実行中に展開を要求した場合の扱い、PrefabでのScript型の保存・復元、展開元を追跡する `PrefabInstance` は今後決める。
