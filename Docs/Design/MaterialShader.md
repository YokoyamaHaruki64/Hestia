# MaterialShader と Forward 描画の設計

2026-11-07 時点で採用した方針。クラスの定義、読み込み手順、現在の制約は [実装仕様書](../Implementation/Graphics/MaterialShader.md) を参照する。

## 責務と所有

| 要素 | 責務と所有するデータ |
| --- | --- |
| `MaterialShader` | Property の共通定義と、各 Pass の描画設定・コンパイル済み Shader・必要な頂点 Stream を所有する。複数の Material が共有する。 |
| `Material` | Shader を借用し、Material ごとの型付き Property 値と GPU 転送用の定数キャッシュを所有する。 |
| `AssetSystem` | MaterialShader、Material、Mesh、Texture の CPU 実体を所有する。取得・登録には型付きHandleを使い、描画提出には解決済みの参照を渡す。 |
| `DXMaterialShaderCompiler` | 解析済みの DSL から HLSL を組み立て、DXC でコンパイルし、Reflection の結果を CPU Asset 用のデータに変換する。 |
| `DX12Backend` | PSO、GPU Buffer、Texture、Descriptor を所有する。Mesh と Material の組を解決し、Pass を描画する。 |

CPU Asset のアドレスは所有側から解放されるまで安定する。Material は Shader への非所有ポインタを持ち、Shader は参照中の Material の逆索引を持つ。Material の付け替えや破棄では旧 Shader の索引を解除し、Shader の破棄では参照先を Material 側から解除する。PSO は Backend が所有し、CPU Asset のポインタを GPU に渡さない。

## Material の値と Shader のレイアウト

- Property名から`MakePropertyID`でIDを作る。頻繁に使う名前はIDを再利用できる。
- Engine内（`Hestia`）では、値の型を問わない`SetProperty`／`FindPropertyValue`と、型を指定して読み、値がなければ既定値を返す`GetPropertyOr<T>`でアクセスする。値は`MaterialPropertyValue`（variant）で受け渡し、具体的な型の値を渡せば暗黙に変換される。Engineの`Material`には型別のSetter／Getterを置かない。Material EditorとEditorのコマンドもこの公開APIを使い、`Material`の内部には触れない。
- Scriptから見える操作は型別にし、GameのFacade（`HestiaGame::Material`の`SetFloat`・`SetColor`・`SetTexture`など）にだけ置く。DLL境界の関数テーブルの中ではvariantのまま受け渡してよいが、Engineの`Material`の関数をDLL境界へ直接公開せず、Scriptにvariantを見せない。 [Game 向け Asset Facade](Asset/AssetFacade.md)
- Material Editor に渡すため、Parser が読む Property の表示名と `Range` の上下限を `MaterialPropertyDesc` に保持する。識別子、`Range` の値型である `float`、GPU 配置は既存の契約に従う。 [Material Editor のレイアウトと入力](Editor/MaterialEditor.md#レイアウトと入力)
- Material の正本は型付きの値。CBuffer はその値を GPU 用に詰めたキャッシュとし、Texture は Handle で保持する。
- 共通 CBuffer の Offset、サイズ、行列の格納順、Texture の Slot は Reflection に従う。同じ Property を複数の Stage や Pass が使うときは、配置が一致することをロード時に確認する。
- Shader の付け替えでは同名・同型の値を引き継ぎ、それ以外は新しい Shader の既定値を使う。付け替えはEngine内からも、GameのFacade（`HestiaGame::Material::SetShader`）からも行える。
- CPU の行列は行優先、変換は行ベクトル規約とする。HLSL の通常のコンパイルは `-Zpr` で行優先配置に揃え、式は `mul(v, M)` と書く。列優先が指定された場合は CBuffer へ詰める段階で Reflection に合わせる。
- 共通 HLSL は `PerFrameBuffer`（`b0`）から時刻、`CameraBuffer`（`b1`）からカメラ定数を読む。 [カメラ定数と Shader の接続](RenderPass.md#カメラ定数と-shader-の接続)

## .matsh の読み込み

1. `AssetTraits<MaterialShader>::Load`がファイルを読み、Parserに渡す。Parser は Property、共通 HLSL、Pass、固定描画設定とエントリーポイントを取り出す。
2. DXMaterialShaderCompiler が Property 宣言を生成し、共通 HLSL と Pass 本文から各 Stage をコンパイルする。HLSL 本文の解釈は DXC に委ね、DSL の Parser はブロック境界と独自 pragma を扱う。
3. Compiler が Reflection を統合し、Pass の Bytecode、描画設定、要求 Stream と、Shader 全体の Property 配置を返す。`AssetTraits<MaterialShader>::Load`はTexture参照を`AssetSystem::Load`で解決し、完成したShaderを返す。登録はAssetSystemが行う。 [読み込みと登録](AssetSystem.md#読み込みと登録)

描画対象は Forward と [ShadowCaster](ShadowMap.md)。Forward は VS と PS が必須。ShadowCaster は VS が必須で PS は任意とし、カラー出力なしの PSO で深度を書き込む。GBuffer の宣言は Parser で扱い、Compiler で未対応として通知する。GBufferの書き方（`#pragma surface`）、`ShadingModel`、`RenderType = UI`は[Hybrid Rendering Pipelineのsurface](Graphics/HybridPipeline.md#matshのsurface)に定め、まだ実装していない。

## Pass の Input Layout と SubMesh 描画

**PSO の Input Layout は Pass が要求する Stream から決まる。** 各 Stream のセマンティクス、フォーマット、スロット、オフセットは Graphics 側の固定規則とする。Pass は `VertexStream` の一覧を重複なしで保持する。

| VS の入力 | Pass が要求する Stream | PSO に追加する入力要素 |
| --- | --- | --- |
| `POSITION` | `Position` | `POSITION` |
| `NORMAL`、`TANGENT`、または両方 | `NormalTangent` | `NORMAL` と `TANGENT` |
| `TEXCOORD0` | `PrimaryTexCoord` | `TEXCOORD0` |
| `COLOR0` | `Color` | `COLOR0` |

スロットは Mesh と共通の番号を使う。例えば VS が `POSITION` と `NORMAL` を要求する場合、Input Layout には `POSITION`、`NORMAL`、`TANGENT` が入り、UV と Color の要素は入らない。描画する Mesh の Stream 構成は PSO の選択に影響しない。必要な Stream が Mesh にない場合は同じスロットへ共通の既定バッファをバインドする。法線と接線のうち片方だけを Mesh に設定する場合、同じ頂点構造体のもう片方には既定値を使う。

描画提出は Mesh と MaterialSlot 順の Material の非所有ポインタ、World行列、インスタンス色を渡す。SubMesh の範囲と Slot から Material を選び、Material が参照する Shader の Pass を描画する。SubMesh が未指定の Mesh は全 Index を Slot 0 に割り当てる。

## 描画順と GPU 資源

- `RenderType` は描画パスへの振り分けに使い、`RenderQueue` は Forward 内の描画順を指定する。深度・ブレンド・ラスタライザの状態には Shader Pass の指定を反映する。 [RenderPassの設計](./RenderPass.md)
- `RenderQueue` は `0`〜`5000` の整数。`Background` は `1000`、`Geometry` は `2000`、`AlphaTest` は `2450`、`Transparent` は `3000`、`Overlay` は `4000` とする。既定は `Geometry`。名前に符号付き整数を続ける `Geometry+1` なども読み込み時に解決する。旧 `.matsh` の `RenderPhase` は `RenderQueue` へ書き換える。
- Shader直下の `[InstancedStruct]` はインスタンス描画を指定する。初版のレイアウトはWorld行列と色。バッチはPSO、Material、Mesh、SubMeshを共有し、個別データをInstance Bufferに並べる。
- PSO キャッシュは、Shader の Handle の `index` と Shader の中の Pass の番号で引く。Pass 配列は Shader の生成時に確定し、Engine は Backend を終了してから Asset を解放する。個別アンロードを導入する時点で、PSO と GPU Material に削除経路を付け、Fence 完了を待つ遅延解放で破棄する。 [アンロードの段階導入](AssetSystem.md#アンロードの段階導入)
- カメラの背景（Sky）も通常のMaterialで描く。Sky Textureは`Sky.matsh`のProperty（`_SkyTexture`）とし、全Shader共通の定数では配らない。空のサンプリング関数`SampleSky`も`Sky.matsh`に置く。反射などで同じTextureを使う場合は、利用者が各Materialに同じTextureを設定する。 [SkyDome](SkyDome.md)
- 同一フレームのDraw間で、同じMaterialの定数とTextureテーブルを共有する。Object定数は通常Drawが使用する分をフレーム用のUploadページから確保する。アップロード領域とDescriptorは、参照したフレームのFence完了後に再利用する。
- 透明物は AABB の中心の奥行きで、奥から手前へ並べる。 [Sort](Graphics/ParallelRender.md#sort)
- GBuffer描画は[Hybrid Rendering Pipeline](Graphics/HybridPipeline.md)、ShadingModelは[LightingShader](Graphics/LightingShader.md)、画面全体の効果は[ScreenEffectShader](Graphics/ScreenEffectShader.md)に定める。どれもまだ実装していない。

Input Layout を Stream 単位で定めることで、Mesh の Stream 構成にかかわらず同じ Pass の PSO を再利用できる。実際の処理は [MaterialShader の実装仕様](../Implementation/Graphics/MaterialShader.md) を参照する。
