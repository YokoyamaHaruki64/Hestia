# Engine と Game の API 構成
---

Gameコードは`HestiaGame`のFacadeを通じてEngineの機能を使う。Engineは`GameEngineAPI`に各APIのアドレスをまとめ、GameRuntimeの生成時に渡す。DLLを越える操作は、受け取った関数ポインタで呼ぶ。 [Game の起動・更新・終了](./GameDLL.md)

## DLL の接続と API の所有
---

| 呼び出し方向 | 接続方法 |
| --- | --- |
| App → Engine | `Engine.dll`をロードし、exportされた`GetEngineAPI`を`GetProcAddress`で取得する。戻り値の`EngineAPI`で起動・更新・終了を呼ぶ |
| Engine → Game | `Game.dll`をロードし、exportされた`GetGameRuntimeAPI`を`GetProcAddress`で取得する。戻り値の`GameRuntimeAPI`と不透明なRuntime Handleを使う |
| Game → Engine | `GameRuntimeAPI::Create`で`const GameEngineAPI*`を借用し、そこから各APIに接続する。Gameは`Engine.lib`なしでビルドする |

通常構成で各DLLがexportするのは接続用の入口1つ。`Test`構成では静的`Game.lib`をリンクし、同じ`GetGameRuntimeAPI`を直接呼ぶ。APIテーブルのレイアウトを共有するため、定義を変更したときはEngineとGameを同じヘッダーでビルドする。境界の型を置くヘッダーは[境界のヘッダーの配置](#境界のヘッダーの配置)に定める。 [Game.dll の境界と所有](GameDLL.md#dll-境界と所有)

EngineとSystemがAPIを所有する。GameCoreはEngineへの接続先を`Detail::EngineConnection::s_api`の1つだけ持ち、`GameRuntime::m_engineAPI`（`Create`で受け取った`GameEngineAPI`の借用）を指す。接続と解除は`GameRuntime`の`Create`と`Finalize`の2か所だけで行う。`Create`は必須のAPI表と関数がすべて揃っているかを`IsComplete`で一度だけ検証してから接続し、終了時はScriptの`OnDestroy`が済んでから解除する。

`Time`・`Logger`・`Scene`・`Input`・`Assets`の各Facadeは個別の接続（`s_api`や`Bind`／`Unbind`）を持たず、`Detail::Engine()`から各表を取る。`Detail::Engine()`は接続中であることを`assert`で確かめるだけで、GameRuntimeの寿命の外からの呼び出しは契約違反とする。Script作者から見た呼び方は変わらない。Entityにひも付くFacadeの値はGame側で保持でき、APIの借用期間は生成元のGameRuntimeの寿命内とする。 [GameRuntime の実装仕様](../../Implementation/GameRuntime/README.md)

Engine側のSystemの`static`窓口は、Engineの起動順で寿命を保証し、窓口の中は`assert`だけにする。ログ付きの実行時確認はDLL境界（`Create`でのAPI表の検証とGameCoreのFacade）に寄せる。ただし、空のFacade（rootの`GetParent()`の戻り値など）が持つ`m_api == nullptr`はFacadeの契約で、`assert`ではなく戻り値で扱う。

## API テーブルの作り方
---

`GameEngineAPI`からたどるAPI表は、状態を持たない関数ポインタの集約構造体に揃える。各表は`Engine/Source/API/<名前>API.cpp`の`Create<名前>API()`（またはconstexprのテーブル）1か所で、Systemの`static`窓口へ結び付ける。表はSystemのポインタを保持せず、`Initialize`／`Finalize`や初期化済みフラグを持たない。

- 読み取りの多い値は、データへのポインタを1つ持ってよい。`TimeAPI`は`const TimeData*`を持ち、`DeltaTime()`などのGetterを間接呼び出しにしない。
- `AssetAPI::GetOperations<T>()`のように、状態を持たない選択用のメンバー関数は置いてよい。
- `GameEngineAPI`はEngineが`LoadGame`で一度だけ組み立てる。実装関数をlambdaにするか名前付きの関数にするかは規定しない。

Processに対応するAPIは、操作の本体をProcessの公開関数に置き、`<名前>API.cpp`は表への対応付けだけを行う。Transformの操作は`TransformProcess`のpublic static関数に置き、保存用のアクセサー（`SERIALIZE_FIELDS`）とEditorも同じ関数を使う。親子の読み取り（`GetParent`／`GetChildren`）だけは`EntityHierarchy`へ対応付ける。MeshRendererの操作も`MeshRendererProcess`の公開関数に置く。Gameからしか呼ばれない操作も同じ扱いにし、呼び出し元によって置き場所を変えない。操作を1つ足すときに書く場所は、API構造体、Processの宣言と本体、対応付け、Facadeの4つ。

Game側には`Fatal`を公開しない。Scriptの不具合はEditorの中で直して再実行するもので、Play中にEditorごと終了させる経路を作らない。Game側は`Error`で記録し、致命的な状態は`assert`などで扱う。Scriptのコールバックとコンストラクターが送出した例外の扱いは[Script のコールバック](Script.md#コールバック)に定める。

## Game から使う API
---

| `GameEngineAPI` のメンバ | Game 側の窓口 | 呼び出し方 |
| --- | --- | --- |
| `time` | `HestiaGame::Time` | Getterは`TimeAPI`が指すEngine所有の`TimeData`を読む。`SetTimeScale`はEngineの関数ポインタを呼ぶ |
| `entity` | `HestiaGame::World` | Entityの生成・破棄、Active、名前・タグ、検索、Processの追加・検索を`EntityAPI`の関数ポインタで呼ぶ。Prefabの配置（`Instantiate`）はEngineのSerializeが行うPrefab展開へ対応付ける |
| `ecsProcess` | `World`と`Transform`／`MeshRenderer` | `World`がFacade型に対応する登録を取得し、Facadeは個別操作の関数ポインタを呼ぶ |
| `log` | `HestiaGame::Logger` | `LogAPI`の`Log`／`Warning`／`Error`を直接呼ぶ。Game側のFacadeが呼び出し位置を補う。`Fatal`は公開しない |
| `asset` | `HestiaGame::Assets` | `AssetAPI::GetOperations<T>()`でMesh・Texture・Prefab・Material・MaterialShaderのテーブルを選び、`Assets::Load<T>`がFacadeを返す。Material固有の操作は`MaterialOperations`を使う。 [Asset Facade](../Asset/AssetFacade.md) |
| `scene` | `HestiaGame::Scene` | `SceneAPI`経由で確定済みの名前・パスを取得し、切り替えを予約する。 [Game への公開](../SceneSystem.md#game-への公開) |
| `input` | `HestiaGame::Input` | キーボード・マウスの入力状態を読み、カーソルの表示・移動範囲を設定する。 [InputSystem の設計](../InputSystem.md) |

`World`のScript操作はGameRuntime内で処理する。複数Entityの検索結果はEngineの作業配列から借用し、`World`がHandleをGame側の配列へコピーしてから借用を終了する。 [World](./World.md) ・ [GameRuntime の型と API](../../Implementation/GameRuntime/Types.md)

### Script に公開する型と操作

| 公開するもの | Script での用途 |
| --- | --- |
| `World`、`EntityHandle`、`ScriptRef<T>` | Entityの生成・検索・破棄、名前・タグ・Activeの操作、Scriptの付け外しと有効化、公開Processの取得。Prefabの配置には`World::Instantiate(prefab)`（`Prefab`のFacadeを渡す）を使う。 |
| `Transform`、`ParentMode`、通常のVector／Quaternion／Matrix | Local・Worldの変換と親子関係の操作、移動やカメラなどの計算。 |
| `MeshRenderer`、`Assets`、`AssetHandle<T>`、`AssetGuid` | Assetの読み込みと参照、Mesh・Material・インスタンスごとのプロパティの設定。Mesh・Texture・Material・Prefabの型名は型付きHandleに使う。 |
| `Time`、`Input`、`Key`、`MouseButton`、`CursorLockMode`、`Logger`、`Scene` | 時間・入力の取得、カーソル設定、ログ、Sceneの名前とパスの取得、切り替え要求。 |

通常の数学型はUtilityの`H_Math.h`を入口とし、Color・Randomなどの汎用機能は用途に応じて個別に使う。`EntityHandle`は各DLL境界で共有する値型。

`Engine/Include/API/AssetTypes.h`に`AssetGuid`、`AssetHandle<T>`と、型付きHandleが使うAsset型の前方宣言を置く。`AssetAPI.h`は関数テーブルで使う共有型をこのヘッダーから取得し、Assetの実体はEngineのAsset側で定義する。GUIDの発行・文字列変換や`.meta`の操作は、Engineと開発ツールが共用するAsset側の処理とする。 [MetaTool の設計](../Asset/MetaTool.md)

Scriptの一括includeは`GameCore/Include/H_Script.h`とし、この公開面を入口とする。公開する共有型は必要な名前を`HestiaGame`に再公開し、`H_Script.h`はグローバルスコープで`using namespace HestiaGame;`を行う。 [C++ Script の入力形式](CppScript.md#入力形式) 関数テーブルや登録・保存処理は、FacadeとGameRuntimeの接続に使う。 [Utility の実装](../../Implementation/Utility/README.md)

Scriptに見える関数の引数と戻り値は、次の規則で境界の型と分ける。

- `Transform`の`GetWorldMatrix`／`SetWorldMatrix`は通常型の`Matrix4x4`を受け渡し、SIMD型との変換はGameCoreのFacadeで行う。DLLのテーブルの中は`Matrix4x4_SIMD`のままとする。変換は128ビットのロード／ストア4回で、DLLの間接呼び出しとEngine側でのEntityの解決に比べて無視できる。Script側で行列計算が多い場合は、1回だけSIMD型に読み込み、計算後に1回だけ戻す。
- Materialのプロパティ値（`MaterialPropertyValue`）はDLLのテーブルの中だけで使い、Scriptに見えるFacadeの関数は型別にする。`HestiaGame::Material`は`SetFloat`・`SetFloat3`・`SetColor`・`SetTexture`などを持ち、`HestiaGame::MeshRenderer`は同じ命名の`SetInstanceFloat`・`SetInstanceFloat3`・`SetInstanceColor`などでインスタンスごとのプロパティを設定する。`RemoveInstanceProperty`・`ClearInstanceProperties`は値の型によらない。
- AssetのFacadeが保持するEngine型のポインタ（`Hestia::Material*`など）は、Engineへ返すだけの不透明な値として扱う。Assetのアンロードを導入する時点で、Handleだけを持つ形へ移す。 [Asset Facade の保持する値](../Asset/AssetFacade.md#保持する値と寿命)

## 境界のヘッダーの配置
---

境界のテーブルは、その関数を実装する側のプロジェクトの`Include/API/`に置く。

| 置き場所 | 置くもの |
| --- | --- |
| `Engine/Include/API/` | Engineが実装する境界。`EngineAPI.h`（App → Engine）、`GameEngineAPI.h`と各API（Game → Engine）、`HESTIA_ENGINE_API`、共有の型（`EntityHandle`、`AssetTypes.h`、`MaterialPropertyValue.h`、`ScriptFieldValue.h`、`SerializedValue.h`など）、EngineのComponentとGameのScriptが共有するフィールド記述子の`SerializeFields.h` |
| `GameCore/Include/API/` | Gameが実装する境界。`GameRuntimeAPI.h`（Engine → Game）と`HESTIA_GAME_API` |
| `Application/Include/API/` | Appが実装する境界。`ApplicationAPI.h`（Engine → App） |

- `Include/API/`には境界の型だけを置く。`Include/API/`のヘッダーがincludeしてよいのは、他のプロジェクトのものを含む`Include/API/`とUtilityだけとする。フォルダ単位ではAppとEngine、EngineとGameCoreの間で双方向の依存になるが、互いの内部（EngineのSystemやGameCoreの`Runtime/`など）には触れない。
- 依存はヘッダーだけで、リンク、ビルド順、実行時の接続（`GetEngineAPI`・`GetGameRuntimeAPI`）、ABIの照合は変わらない。
- 他のプロジェクト（GameCore・App・Tools・SDKの利用側）から読まれるヘッダーは、同じプロジェクトの中からもリポジトリルート基準のパス（`#include "Engine/Include/API/EntityHandle.h"`など）でincludeする。 [include パス](../../CodingStandard.md#include-パス)
- GameCoreのScript向けFacadeは、Asset・Input・Logger・Scene・Timeを`GameCore/Include/Facade/`に、Processに対応するものを`GameCore/Include/ECSFacade/`に置く。

## Process・API・Facade の登録
---

| 要素 | 責務 | MeshRenderer の例 |
| --- | --- | --- |
| Process | ECSがphaseごとに実行する一括処理と、Entity単位の操作の本体 | `MeshRendererProcess::Run`が描画データを提出する |
| API | `EntityHandle`を受け取り、Engine側でEntityとComponentを解決して個別に操作する関数の表。本体はProcessの公開関数に対応付ける | `MeshRendererAPI::SetMaterial`が指定されたMaterialSlotを更新する |
| Facade | Gameが値として保持し、保持した`EntityHandle`とAPIポインタを使って呼ぶ | `HestiaGame::MeshRenderer::SetMaterial(index, material)` |

公開するProcessはECS初期化時に`REGISTER_GAME_PROCESS(API, 関数, phase)`で登録する。ECS登録が成功したら、該当APIの`ECSProcessBinding<API>`に`ProcessHandle`を格納する。HandleはEngineの登録済みProcess配列の添字を表し、`EntityAPI`が追加・検索の際に解決する。Engine内で使うProcessは`REGISTER_PROCESS(関数, phase)`で登録する。現在は`Transform`と`MeshRenderer`を公開しており、`PreRender`ではTransformを更新してからMeshRendererが描画データを提出する。 [ECS の設計](../ECS.md)

Facade内の`using API = Hestia::MeshRendererAPI;`が、`World`に対応する型を伝える。`ECSProcessAPI::Get<API>()`は型に対応する`Member`オーバーロードをコンパイル時に選ぶ。`ECSProcessAPI`は手書きの構造体で、公開Processごとに`ECSProcessBinding<API>`のメンバー、`Member`オーバーロード、`ECSProcessAPI.cpp`の`CreateECSProcessAPI()`での初期化の3行を持つ。書き忘れはFacadeの`Get<API>()`がコンパイルエラーにする。`GetProcess<T>`はその登録のAPIポインタを使い、`AddProcess<T>`と`FindEntitiesWithProcess<T>`は同じ登録の`ProcessHandle`を使う。保持したFacadeは操作のたびにEngine側でEntityを解決するため、Archetypeの移動をまたいで使える。 [World からの操作](World.md)

## 公開 Process の追加手順
---

ComponentとProcessの実装、公開APIとFacadeの接続、`ECSProcessAPI`への追加、Game側の利用までをECS開発手引きに記載する。 [公開 Process の API と Facade](../../Implementation/ECS/DevelopmentGuide.md#公開processのapiとfacade)

## 初期の描画経路
---

初期段階ではGame向け`GraphicsAPI`の追加を保留する。Gameは`Transform`と`MeshRenderer`を使ってEntityの位置・姿勢とMesh・Material・インスタンスごとのプロパティを設定する。`GetMaterial(index)`と`SetMaterial(index, material)`の`index`はMaterialSlotの添字で、`Assets::Load<Material>(path)`などで取得した`Material`のFacadeを渡す。`SetMaterial`で配列を広げたときは、間のスロットを空にする。 [MeshRenderer の実装仕様](../../Implementation/ECSProcess/MeshRenderer.md)

ビューと射影はEngineのデバッグシーンが設定し、`MeshRendererProcess`が描画データを`GraphicsSystem`に提出する。追従カメラや視点切り替えを扱う段階では、カメラのTransformや画角を`Camera`のProcess／API／Facadeから操作する案を検討する。画面全体の設定をGameが変更する要件が出た場合に、その操作を`GraphicsAPI`の候補とする。 [描画の設計](../RenderPass.md)
