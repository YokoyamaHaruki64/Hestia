# Unity ECS / MonoBehaviour との性能比較（予備検証）

- 計測日: 2026-12-05
- 状態: 予備検証。実装仕様や正式な性能保証ではない。

## 1. 検証目的・条件

Hestia の ECS 基盤と、OOP 形式の Script API を経由した場合の性能を、Unity ECS および従来の MonoBehaviour と比較する。

- 100,000 個の Cube（100 × 25 × 40 の格子）を生成し、毎フレーム回転させる。
- 格子配置・初期回転・6 色の配色（5 セル単位）を揃える。
- 簡易 Unlit シェーダーとインスタンシング描画を使用する。実際のバッチ構成・描画条件の一致は再確認が必要。
- 主比較は物理なし、Unity の Job Worker 数を 0 に設定した状態。Hestia の ECS はメインスレッドで実行する。
- Unity の Render Thread は動作している。Hestia は Render Thread 未分離。
- Editor 上での測定。CPU/GPU、Unity・Entities のバージョン、ビルド構成、Burst 適用状態などの詳細は未記録。

## 2. 更新・描画準備の計測結果

| 実装 | CPU 処理時間 | 計測範囲 |
| --- | ---: | --- |
| Unity MonoBehaviour | 85.54 ms | UpdateScene 全体 |
| Unity ECS | 8.89 ms | SimulationSystemGroup + PresentationSystemGroup |
| Hestia Script + ECS | 約 12 ms | Script による回転操作 + ECS の行列更新・RenderItem 提出 |
| Hestia ECS 直接操作 | 約 6〜8 ms | ECS による回転操作・行列更新・RenderItem 提出 |

Hestia の値は報告値およびプロファイラ画像の安定区間からの概算。約 8 ms は初回、約 6 ms は直近の測定であり、差の原因は未検証。

### Unity の内訳（Job Worker 無効・物理なし）

| 項目 | MonoBehaviour | ECS |
| --- | ---: | ---: |
| 回転操作を含む Script / System | 59.03 ms | 4.34 ms |
| Simulation のその他（行列更新等） | — | 0.77 ms |
| UpdateAllRenderers / Presentation | 25.89 ms | 3.78 ms |
| UpdateScene 全体 | 85.54 ms | 9.31 ms |
| RenderPlayModeViewCameras | 46.03 ms | 4.68 ms |
| CPU フレーム時間 | 152.51 ms | 15.51 ms |

MonoBehaviour の UpdateAllRenderers 内には TransformChangeSystem (21.61 ms) が含まれる。ECS の Presentation 内には Bounds 更新・GPU Upload 準備等が含まれる。親子マーカーは重複加算しない。ECS の RotateECS は TransformSystemGroup より前に実行するよう順序を修正済みの測定値を採用。

### 結果の解釈

- Unity MonoBehaviour の UpdateScene と Hestia Script + ECS の時間比は約 7.1 : 1。OOP 形式の操作インターフェースを利用した今回の負荷試験では Hestia が大幅に短い処理時間を記録した。
- Unity ECS と Hestia ECS は、Worker 無効条件で同程度の時間水準にある。
- Hestia 内で Script 経由を ECS 直接操作へ置き換えると、初回計測では約 12 ms → 8 ms（約 33% 削減）。
- ただし Hestia は内部 ECS を利用するため、純粋な OOP アーキテクチャ同士の比較ではない。Unity は World Bounds 更新等を含む一方、今回の Hestia の ECS 計測では Bounds 更新を行っていない。GPU 転送、カリング、描画データ準備の範囲も一致していないため、処理時間比は参考値とする。

## 3. Transform 操作回数による負荷増加

各オブジェクトの回転操作を 1 回から 2 回に増やした場合の比較。

| 項目 | Unity MonoBehaviour | Hestia Script |
| --- | ---: | ---: |
| 1 回 | 59.03 ms | 約 18.18 ms（55 FPS） |
| 2 回 | 67.42 ms（別の測定では 75.84 ms） | 約 25.00 ms（40 FPS） |
| 増加時間 | 8.39〜16.81 ms | 約 6.82 ms |
| 1 個あたりの増加時間 | 約 84〜168 ns | 約 68 ns |

Unity は BehaviourUpdate の測定値、Hestia は FPS から逆算したフレーム時間であり、同一の計測範囲ではない。Hestia の増加時間を Transform API 単体のコストと断定しない。Unity の後続 UpdateAllRenderers は 25.89 ms → 25.25 ms の測定例があり、操作回数の増加に比べて変動が小さい。

今後は操作 0・1・2・5・10 回の Script 実行時間を同一条件で測り、固定費と追加操作のコストを切り分ける。Transform 参照のキャッシュや TRS 一括設定も比較候補とする。

## 4. フレーム全体の課題

Hestia のプロファイラでは ECS 約 6 ms、Draw CPU 約 4.8 ms、Editor UI 約 11 ms に対し、表示 FrameTime は 43.58 ms（22.9 FPS）だった。GPU Wait はほぼ 0 ms。グラフの安定区間と FrameTime は同一フレームの値とは限らず、未計測区間の存在も未確定。

Unity ECS の通常の並列動作では Simulation + Presentation 約 5.67 ms の測定例があり、Worker 無効時より短い。ワールド行列更新・Bounds 更新・GPU Upload 準備等の並列実行が確認された。Hestia はフレーム全体の性能で Unity ECS に劣っており、ECS 単体の性能だけで優位性は判断できない。

| 課題 | 改善・検証方針 |
| --- | --- |
| Script の間接アクセス | コンポーネント解決・API 呼び出し・Dirty 更新のコストを分離し、アクセス集約を検討 |
| ゲーム固有の大量処理 | Game 側から独自 Component / Process を登録できる ECS Injection（構想） |
| ECS の直列実行 | JobSystem、チャンク単位の並列化 |
| 描画処理の直列実行 | Render Thread の分離 |
| Editor UI の負荷 | 詳細計測、Editor を除いた実行比較 |
| FrameTime と個別計測の不一致 | 同一フレームの Application Total、ProcessMessages、FixedUpdate、FrameExecute、Frame Limiter、未計測時間を計測 |
| 比較条件の差異 | Bounds、カリング、GPU 転送、描画解像度、最適化設定等を統一 |

## 5. 今後の追加検証

既存の DX12 初期化コードをベースに、従来型 OOP・コンポーネント指向の簡易フレームワークを作成する。Scene / GameObject / Component / Transform / MeshRenderer / RotateScript とインスタンシング描画を備える想定。Hestia の ECS 自体を置換するのではなく、別の比較用実装として用意する。

| 方式 | 状態 |
| --- | --- |
| Unity MonoBehaviour | 計測済み |
| Unity ECS | 計測済み |
| Hestia Script + ECS | 計測済み |
| Hestia ECS 直接操作 | 計測済み |
| C++ / DX12 非 ECS フレームワーク | 未実装・未計測 |

描画方式や更新内容を揃え、言語・ランタイムの差と、アーキテクチャ自体の差を可能な限り切り分ける。正式な外部公開に向けてウォームアップ後の複数フレームの中央値・分布、実行環境、計測範囲を記録する。

## 6. 結論

今回の予備検証では、OOP 形式の操作インターフェースを提供しつつ内部で ECS を利用する Hestia の設計方針を支持する結果が得られた。ECS 直接操作は Unity ECS の Worker 無効時と同程度の処理時間水準を示し、Script 経由でも Unity MonoBehaviour より短い処理時間を記録した。

一方で、実装機能・計測範囲・並列化の条件に差があり、エンジン全体の性能優位性や ECS アーキテクチャ単独の優位性を証明したものではない。計測精度の改善、ECS Injection、並列実行基盤と Render Thread の整備、非 ECS の C++ 実装との比較を進める。
