# UI システム

初版は Game ビュー全体に表示するスクリーンスペース UI を実装する。Canvas、UI の親子レイアウト、テクスチャ付き矩形の描画を対象とする。この文書は UI 導入時の設計を定める。導入前の必須 Component、3D Transform、描画経路は既存の設計書に記載する。 [ECS](../ECS.md) ・ [Transform](../Transform.md) ・ [RenderPass](../RenderPass.md)

## Entity の生成と Component

| Component | 責務 |
| --- | --- |
| `Canvas` | 基準解像度を保持する。初期値は `1920 × 1080`。 |
| Canvas の計算結果 | 実描画サイズから求めた倍率、論理解像度、正射影行列を保持する。 |
| `UITransform` | Anchor、Pivot、Position、Size、Rotation、Scale の設定値と Dirty 状態を保持する。 |
| `TransformCache` | 計算済み行列を保持する。3D では Local から World、UI では矩形のローカル座標から Canvas 内の論理座標への変換を表す。 |
| `TransformHierarchy` | 親と直属の子を Entity Handle で保持する。3D と UI で共用する。 |
| `UIImage` | `MainImage`、Material、色、`Priority` を保持する。 |

Canvas の設定値と計算結果は区別する。計算結果を保持するための独立した Component は、分離が必要になったときに設ける。

`Name`、`Tag`、`Layer`、`TransformHierarchy` は共通の構成とする。生成入口が用途に応じて加える型を選ぶ。表の UI 向け関数名は仮称。

| 生成入口 | 共通構成に加える Component |
| --- | --- |
| 既存の `CreateEntity()`、Editor の `CreateEmpty` | `Transform`、`TransformCache` |
| `CreateCanvas()` | `Canvas`、`UITransform`、`TransformCache` |
| `CreateUI(parent)` | `UITransform`、`TransformCache` |
| 画像付き UI の生成 | `UITransform`、`TransformCache`、`UIImage` |

UIの生成入口（`CreateCanvas`・`CreateUI`・画像付きUIの生成）はECSではなくUIモジュールに置く。ECSの汎用操作（`CreateEntity<Components...>()`）と`UITransformProcess::SetParent`だけで書き、ECSの内部には触れない。 [ECSの公開操作](../ECS.md#公開操作)

Engine 内部の可変長テンプレート `CreateEntity<Components...>()` は、共通構成と指定した型を Registry で型 ID に解決し、既存の型 ID 列を受け取る生成経路へ渡す。Entity は対象 Archetype に直接構築する。Game DLL の既存の `World::CreateEntity()` は従来どおり 3D 構成を生成する。Prefab と Scene は保存された構成から復元する。モデル由来の Prefab は各ノードに 3D の構成と Local TRS を保存する。 [World](../GameRuntime/World.md) ・ [Component のシリアライズ](../Serialize/ComponentSerialization.md)

3D と UI のどちらに属するかは生成時の Component 構成で決まる。Entity は生成時に選んだ `Transform` または `UITransform` と、共用型の `TransformCache` を破棄まで保持する。

`AddProcess` が `Transform` と `UITransform` のどちらかを追加しようとしたとき、反対側の型が存在すれば Warning を記録して要求を拒否する。この判定は Engine 側で既存の `ProcessKey` を使い、Component 構成を変更する直前に行う。保留された要求も反映時点の構成で判定する。

## Canvas の座標系

UI は左上を原点とし、X は右、Y は下へ進む。Position と Size の単位は Canvas 上の論理ピクセルとする。

```cpp
const float canvasScale = std::min(
    screenSize.x / referenceSize.x,
    screenSize.y / referenceSize.y);
const Vector2 canvasSize = screenSize / canvasScale;
```

`screenSize` は Game ビューの実描画サイズ、`referenceSize` は Canvas の基準解像度、`canvasSize` は論理解像度。縦横で共通の倍率を使い、画面全体を描画領域とする。基準解像度とアスペクト比が異なる場合は論理解像度が変わる。

| 実描画サイズ | 倍率 | 論理解像度 |
| --- | ---: | --- |
| 1920 × 1080 | 1 | 1920 × 1080 |
| 3840 × 2160 | 2 | 1920 × 1080 |
| 1280 × 720 | 約 0.667 | 1920 × 1080 |
| 2560 × 1080 | 1 | 2560 × 1080 |
| 1440 × 1080 | 0.75 | 1920 × 1440 |

Canvas ルートの有効な矩形は左上 `(0, 0)`、サイズは論理解像度、行列は単位行列とする。Canvas 直下の UI はこの矩形を基準に配置する。リサイズで変化する値は Canvas の計算結果に保持する。ルートの `UITransform` の設定値は、解像度変更時にも維持する。

## UI レイアウト

| 設定 | 意味 |
| --- | --- |
| Anchor | 親矩形上の配置基準点。 |
| Pivot | 自身の矩形上の配置基準点で、回転中心も兼ねる。 |
| Position | 親の Anchor から自身の Pivot までの相対位置。 |
| Size | レイアウト上の基準矩形サイズ。 |
| Rotation | Pivot を中心とする Z 軸回転。 |
| Scale | Pivot を中心とする X、Y 各軸の倍率。初期値は `(1, 1)`。 |

Anchor と Pivot はそれぞれ独立して 3 × 3 の位置から選ぶ。各軸の係数は `0`、`0.5`、`1`。Position が `(0, 0)` なら、自身の Pivot と親の Anchor が一致する。

自身の矩形の左上を頂点座標の原点とし、DirectXMath の行ベクトル規約で合成する。`anchorOffset` と `pivotOffset` の乗算は成分ごとに行う。

```cpp
anchorOffset = parentSize * anchor;
pivotOffset = size * pivot;
local = Translation(-pivotOffset)
    * Scaling(scale.x, scale.y, 1.0f)
    * RotationZ(rotation)
    * Translation(anchorOffset + position);
world = local * parentWorld;
```

`world` を `TransformCache` に保持する。`parentWorld` には親の移動・回転・拡縮が含まれ、親の Scale で子もまとめて拡縮できる。親から継承する変換を適用する前の表示サイズは、`size * scale` の成分ごとの積で決まる。Size は自身の矩形と Pivot、子の Anchor の計算に使う。親の Size に応じて子の Anchor 位置が変わり、子自身の矩形サイズは子の Size で決まる。

## 階層と更新

`TransformHierarchy` のリンク検査、更新、走査、破棄時の解除は共通処理で行う。座標計算と Dirty 伝播は 3D と UI がそれぞれ担当する。Editor の階層表示、Scene の保存・復元、親の破棄に伴う子孫の破棄は共通の親子関係を使う。

親子関係の読み取りは3DとUIで共通の`EntityHierarchy`だけを使う。UIの親の変更は`UITransformProcess::SetParent`を入口とし、`EntityHierarchy`の構造だけの付け替えを外から直接呼ばない。`UITransformProcess`はECSの公開操作だけを使い、`ECSSystem`への`friend`を持たない。 [Transformの親子関係の入口](../Transform.md#transformhierarchy)

Anchor、Pivot、Position、Size、Rotation、Scale または親子関係を変えたときは対象と子孫を Dirty にする。Canvas の論理解像度が変わったときは配下の UI を Dirty にする。行列の更新は親から子へ進め、描画側は計算済みの行列を読む。

配置を保証するのは Canvas 配下の UI 階層とする。3D と UI が混在した階層の表示位置は仕様外とし、計算に必要な親の情報が欠ける枝は更新・描画をスキップする。階層操作、保存・復元、破棄は座標計算の成否に依存させない。

Editor で UI の親を変更する際は、初版では Position と Rotation などの設定値を維持し、移動先の親の矩形を基準に再計算する方針とする。

## 描画

### ECS の更新と描画提出

`PreRender` には、Canvas 更新 → `UITransformProcess` → `UIImageProcess` の依存順で処理を登録する。同じ phase 内では ECS が登録順に実行する。`MeshRendererProcess` と `UIImageProcess` はそれぞれの行列更新が済んでから描画データを提出する。 [ECS の Process](../ECS.md#process-と構造変更)

1. Game ビューの実描画サイズから Canvas の倍率、論理解像度、正射影行列を更新する。
2. `UITransformProcess` が Dirty な UI を親から子の順に更新し、`TransformCache` に書く。
3. `UIImageProcess` が有効な Entity を共用 `RenderData` として `GraphicsSystem::Submit` に渡す。提出は `RendererKind::UI` と型消去 context を持つ。context には Canvas 投影、`MainImage`、Priority を入れ、Submit がその値をフレーム領域にコピーする。World 行列と色、Mesh、Material は通常の描画提出と共通の項目を使う。

座標系を共用 Cache の利用側で区別する。`CameraProcess` は `Camera`、`MeshRendererProcess` は `MeshRenderer`、`UIImageProcess` は `UIImage` を要求する。UI の描画は基準矩形の Size を参照するため `UITransform` も要求する。

### 共通の矩形と座標変換

すべての画像で組み込みの `quad` Mesh を共有する。頂点は中心原点で、UV は矩形全体を `(0, 0)` から `(1, 1)` に対応させる。

描画提出時に中心原点の Quad を UI の左上原点に移し、Y を反転してから Size を適用し、計算済みの変換へ合成する。UITransform の Scale は計算済み行列に含まれる。

```cpp
const auto drawWorld = Matrix4x4_SIMD::Translation(0.5f, -0.5f, 0.0f)
    * Matrix4x4_SIMD::Scaling(size.x, -size.y, 1.0f)
    * cache.worldMatrix;
```

頂点シェーダーは `position * drawWorld * projection` の順で変換する。正射影は Canvas の論理解像度を範囲とする。

```cpp
const auto projection = XMMatrixOrthographicOffCenterLH(
    0.0f, canvasSize.x, canvasSize.y, 0.0f, 0.0f, 1.0f);
```

Viewport は実描画サイズに合わせる。正射影と Viewport が論理座標から実ピクセル座標への変換を担うため、頂点座標には `canvasScale` を直接掛けない。

### UIImage と Material

`UIImage` は `MainImage` を `AssetHandle<Texture>`、Material を `AssetHandle<Material>` として持つ。標準 UI Material を使う画像は `MainImage` の指定だけで描ける。色の既定値は白とし、画像ごとの描画データとして渡す。Scene と Prefab にはテクスチャと Material の参照を GUID で保存する。 [MaterialShader](../MaterialShader.md) ・ [Component のシリアライズ](../Serialize/ComponentSerialization.md)

Material と MaterialShader は画像ごとに選べる。同じ Material を使う複数の画像も、描画ごとに異なる `MainImage` を参照できる。Root Signature に SRV 1個分の descriptor table を設け、`UIRenderPass` が各 Draw で `MainImage` をバインドする。描画対象の Texture Handle と Priority は型消去 context にまとめ、World 行列と色は共有 `RenderObjectData` に置く。

```hlsl
Texture2D MainImage : register(t0, space3);
```

Material の共通パラメータと追加テクスチャには既存の Material バインドを使う。Material のテクスチャは `space1`、画像ごとの `MainImage` は `space3` で参照する。標準・カスタム UI シェーダーはこの `MainImage` をサンプリングできる。Descriptor は既存の shader-visible SRV heap を共用する。

### 描画 Pass の実行順

`DX12Backend` は Pass を `std::vector<std::unique_ptr<IRenderPass>>` で保持し、同じ添字の Command 列を渡す。フレームに一度、登録順に `Build` と `Sort` を行う。UI Renderer の Shader は RenderType にかかわらず全 Pass を UI の Command 列へ積み、`UIRenderPass` が context の Priority で安定ソートする。 [RenderPass](../RenderPass.md)

ビューの Shadow Map を記録した後、そのビューの Color と Depth を設定する。Forward は Game と Scene の両方、UI は Game の Color に重ねて記録する。UI は Color を出力できる Forward の PSO を使う。フレーム終了時は Backend が Command 列と共有描画データを破棄する。ポストエフェクトは Forward と UI の間に置く。導入時に、UIのShaderは`RenderType = UI`へ移し、ToneMapの後の画面へ描く。 [出力先の種類](../Graphics/HybridPipeline.md#出力先の種類)

同じ Canvas 内では画像を `Priority` の昇順で描き、値の大きい画像を手前に重ねる。既定値は `0` とし、同値は安定ソートでそのフレームの収集順を維持する。画像は三角形で構成した矩形を使うため、Shader Pass の Topology は `Triangle` とする。描画順で画像を重ねる場合は Shader Pass の `ZTest` と `ZWrite` を `Off` にする。組み込み UI Shader はこの設定を使う。

## 後続の設計

ワールド空間 UI、ネストした Canvas、複数 Canvas 間の詳細な描画順、倍率方式の選択、Stretch Anchor、自動レイアウト、Flexbox、スクロール、マスク・クリッピング、テキスト、ボタンと入力イベントは後続で扱う。

入力を追加する場合、スクリーン座標を `canvasScale` で割って論理座標へ変換する。回転・拡縮した矩形の当たり判定には計算済み行列の逆行列を使い、入力点を矩形のローカル座標へ戻す。イベント伝播、フォーカス、重なった要素の入力優先順位は入力の設計で決める。
