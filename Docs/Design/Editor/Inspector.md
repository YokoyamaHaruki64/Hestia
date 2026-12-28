# Process 単位の Inspector

本書は採用する Inspector の設計を定める。現行の実装は Component の保存フィールドから Inspector を組み立て、Transform を World TRS で編集する。

## 定義と登録

Componentはデータと保存対象を宣言する。Processは`Run`を定義し、関連する設定を表示する場合は`BuildInspector()`を宣言する。Inspectorの表示対象、表示名、順序、UI種別、読み書きはProcessの`BuildInspector()`で決まる。Scene／Prefabの保存対象と読み書きはComponentの宣言で決まる。Componentの依存先はデータと保存・復元に必要な共通処理に限る。 [Componentのシリアライズ](../Serialize/ComponentSerialization.md)

### 宣言と定義の置き場所

ProcessにはInspectorの宣言だけを置き、定義はEditor側に分ける。下位SystemはEditorの型とImGuiを知らない。 [設計方針](../../DesignPrinciples.md)

- Processのヘッダーは`#if HESTIA_EDITOR`の中に、`InspectorBuilder`・`InspectorLayout`の前方宣言と`static InspectorLayout BuildInspector(InspectorBuilder builder);`の宣言1行だけを置く。Editorのヘッダーはincludeしない。
- 定義と専用の描画補助（`DrawScale`・`DrawAlignmentGrid`など）は`Engine/Source/Editor/Inspectors/`の.cppに置き、Editor構成でだけビルドする。対象はCamera・DirectionalLight・MeshRenderer・Transform・UIの各Processとする。
- Processの登録情報が持つInspectorの関数ポインタだけは`#if HESTIA_EDITOR`で囲む。ほかの登録情報と、Inspectorが使うECS・Sceneの操作は全構成で公開する汎用APIとする。 [ECSの公開操作](../ECS.md)

`RegisterProcess<Process>()`は`requires`でECSが扱える`Run`の型を確認し、`&Process::Run`を既存のECS登録へ渡す。登録に成功したら、Editor構成で`requires`により`BuildInspector(InspectorBuilder builder)`の有無を判定し、宣言があれば関数ポインタを登録情報に残す。Editorは初期化時にProcess一覧からこの関数を一度ずつ呼ぶ。Processはメソッドチェーンで項目を宣言し、`builder.Build()`で`InspectorLayout`を返す。Editorは登録時に得た`ProcessHandle`とLayoutを対応付ける。

`InspectorLayout`は`std::vector<std::unique_ptr<IInspectorItem>>`を宣言順に所有する。`Property<T>`と`HeaderItem`が`IInspectorItem`を実装する。`T`は値型で、項目ごとに表示名、アクセス操作、属性、描画関数を持つ。ひとつのLayoutから複数のComponentを参照できる。同じメンバーを複数のProcessに表示する場合も、各項目が独立したUI設定を持ち、現在値は同じComponentから取得する。

InspectorはEntityの共通項目（Active・Static〔`StaticTag`。`SetEntityStaticCmd`が`TransformProcess::SetStatic`で親子不変条件を反映し、変更されたEntity一覧で一括Undo / Redo・未保存判定に対応〕・`Name`・`Tag`・`Layer`）をProcessを介さず先頭に置く。次に選択Entityの現在のArchetypeから各Processの所属構成（`IsIncludedIn`判定）に一致する一覧を取得し、Layoutが登録されているProcessをセクションとして表示する（`StaticTag`を付与しても対象Processのセクションは維持される）。セクション順にはEditorの表示登録順を使う。`Add Process`には名前付きで登録したProcessを並べ、CanvasやUITransformも同じ登録経路を使う。Scriptの欄はGameRuntimeの照会経路を使い、Missing Scriptの欄は全構成で公開する`SceneSystem::GetMissingScriptGuids`で未登録のScript GUIDを知らせる。 [ArchetypeのProcess一覧](../ECS.md#inspector-の-process-一覧) ・ [ProcessとScriptの追加](../Editor.md#process-と-script-の追加)

## Builder の宣言

```cpp
InspectorLayout CameraProcess::BuildInspector(InspectorBuilder builder)
{
    builder.Property<&Camera::fov>("Field of View")
           .Header("Shadow")
           .Property<&Camera::cascadeCount>("Cascade Count")
           .Slider(1u, 4u)
           .Property<&Camera::shadowDistance>("Shadow Distance")
           .Drag(0.5f);

    return builder.Build();
}
```

`Property<&Component::Member>(name)`は編集対象と表示名を登録する。ウィジェットを選ばないPropertyは値型の既定（`Default`）を使う。`Drag(speed)`・`Slider(min, max)`・`DropAsset(type)`・`Custom(draw)`などのウィジェットを選ぶ呼び出しは、1つのPropertyに1回だけ書ける。`Header(name)`は名前と区切りを描く独立した項目として追加し、`InspectorEditState{}`を返す。値を持たないテキストやボタンも独立した項目として追加できる。Worldを変更するボタンは共通の編集キューにコマンドを積む。

ウィジェットの種類に付く値（Sliderの範囲、Dragの速さ、DropAssetのAssetの種類など）は種類ごとに決まっているため、選ぶ呼び出しの引数で渡す。省略できる値は既定の引数にする（`Drag(float speed = 0.1f)`）。プロパティ全体に付くもの（`ReadOnly()`、`Getter(...)`、`Setter(...)`、次の`Property`・`Header`・`Build`へのつなぎ）はFluentの呼び出しのまま残し、ウィジェットの選択の前後どちらに書いてもよい。

| 宣言 | 扱い |
| --- | --- |
| `.Property<...>(name)` | 値型の既定のウィジェットを使う |
| `.Property<...>(name).Drag()` | Dragを既定の速さ`0.1f`で使う |
| `.Property<...>(name).ReadOnly().Slider(min, max)` | Sliderを使い、読み取り専用にする。`ReadOnly()`はウィジェットの選択と順序を問わない |
| `.Property<...>(name).Slider(min, max).Drag(0.5f)` | ウィジェットを2回選んでいるため定義エラーとする |

値型に対応しないウィジェットの選択は`requires`でコンパイルエラーにする。ウィジェットの2回目の選択やSliderの上下限の逆転などはBuilderが定義エラーとして記録し、`Build()`はログを出して空のLayoutを返す。`ReadOnly`は項目の属性フラグで管理し、描画時の入力可否とコマンド発行に反映する。

## メンバーの解決と描画

`Property<&Component::Member>()`から、`EntityHandle`を受けて`ECSSystem::GetComponent<Component>()`で現在のComponentを引き、メンバポインタを適用する解決関数を生成する。Layoutはこの関数を保持する。描画とコマンド実行の入口では`ECSSystem::IsLive()`で対象の生存を確認し、Componentを取得できる間だけメンバーを借用する。 [Componentの取得](../../../Engine/Include/ECS/ECSSystem.h#L208)

型付きの関数ポインタ `T (*getter)(EntityHandle)` と `bool (*setter)(EntityHandle, const T&)` を個別に指定できる。未指定の側はメンバーを直接読み書きする。Getter だけを指定した欄は Getter から読み、書き込みにはメンバーを使う。読み取り専用にする場合は `ReadOnly()` を指定する。検証や更新通知が必要なフィールドには、同じ値型を受け取る既存の Setter を登録する。

ウィジェットの選択と宣言の確認はBuilderが担当する。確定した`Property<T>`は描画関数を一つ持つ。

```cpp
enum class InspectorItemFlags : std::uint32_t
{
    None = 0,
    ReadOnly = 1,
};

template<class T>
using DrawUIFn = std::function<InspectorEditState(EntityHandle entity, const char* name, T& value,
    InspectorItemFlags flags)>;
```

`flags`はビットフラグとして扱う。属性を追加するときは`1u << 1`、`1u << 2`のように独立したビットを割り当てる。Propertyが自身の属性を描画時に`flags`引数として渡す。`ReadOnly`の場合は描画関数側で値の入力を抑止し、Propertyもコマンド発行時に編集可否を確認する。Editorの状態による入力の無効化は、パネルのImGuiスコープで扱う。

Builderはウィジェットを選ぶ呼び出しの引数を覚えたlambdaを作り、`Property<T>`の`DrawUIFn<T>`に保存する。例えば`.Slider(min, max)`は、`InspectorUI::SliderFloat(name, value, min, max, flags)`を呼ぶlambdaを保存するだけで、描画時に`Property::DrawUI`がそれを呼ぶ。型を消した設定の保持、手書きの削除関数、ウィジェットの選択を追跡する状態は持たない。

```cpp
// float の Property で .Slider(min, max) が保存する描画
property.draw = [min, max](EntityHandle, const char* name, float& value, InspectorItemFlags flags)
{
    return InspectorUI::SliderFloat(name, value, min, max, flags);
};
```

対象のEntityは描画の引数で渡る。描画用にほかの値が必要なCustomは、引数のEntityから必要なComponentを読む。選択をまたいで保つ状態（Scale Linkなど）は、Customに渡すlambdaが値で保持する。Layoutの生存中はlambdaも生存するため、状態は選択Entityが変わっても引き継がれる。編集コマンドにはPropertyの編集値だけを渡す。

Editorは`IInspectorItem::DrawUI()`を宣言順に呼ぶ。`Property<T>`は現在値のコピーを作り、対象のEntity、名前、コピー、`flags`を保存済みの描画関数へ渡す。描画関数はラベルと入力欄を描き、`InspectorEditState`で値の変更と操作の継続を返す。値が変わったときは編集コマンドを予約する。ImGuiの入力状態は表示名から独立させ、Entity、Process、項目の組で識別する。選択が変われば途中入力を破棄する。

### InspectorUI の描画関数

値編集の標準ウィジェットは`InspectorUI`の関数に一本化し、操作と値型ごとに定義する。ComponentのProperty、Scriptの欄、Materialの欄は同じ関数を使い、同じ操作感とUndoの単位になる。関数は範囲や速さなどウィジェットに付く値を引数で受け取るため、Builderのlambdaからも、Script・Materialの欄からも直接呼べる。Customも同じ`DrawUIFn<T>`の形のlambdaを登録できる。

```cpp
namespace Hestia::InspectorUI
{
    InspectorEditState Header(const char* name);

    InspectorEditState Checkbox(const char* name, bool& value, InspectorItemFlags flags);
    InspectorEditState InputText(const char* name, std::string& value, InspectorItemFlags flags);
    InspectorEditState InputInt32(const char* name, std::int32_t& value, InspectorItemFlags flags);
    InspectorEditState InputUInt32(const char* name, std::uint32_t& value, InspectorItemFlags flags);
    InspectorEditState ComboInt32(const char* name, std::int32_t& value, std::span<const char* const> choices,
        InspectorItemFlags flags);

    InspectorEditState DragFloat(const char* name, float& value, float speed, InspectorItemFlags flags);
    InspectorEditState DragVector2(const char* name, Vector2& value, float speed, InspectorItemFlags flags);
    InspectorEditState DragVector3(const char* name, Vector3& value, float speed, InspectorItemFlags flags);
    InspectorEditState DragVector4(const char* name, Vector4& value, float speed, InspectorItemFlags flags);
    InspectorEditState DragRotation(const char* name, Quaternion& value, float speed, InspectorItemFlags flags);

    // Script と Material の欄のために足す型
    InspectorEditState InputInt64(const char* name, std::int64_t& value, InspectorItemFlags flags);
    InspectorEditState InputUInt64(const char* name, std::uint64_t& value, InspectorItemFlags flags);
    InspectorEditState DragDouble(const char* name, double& value, float speed, InspectorItemFlags flags);
    InspectorEditState DragMatrix3x3(const char* name, Matrix3x3& value, float speed, InspectorItemFlags flags);
    InspectorEditState DragMatrix4x4(const char* name, Matrix4x4& value, float speed, InspectorItemFlags flags);

    InspectorEditState SliderFloat(const char* name, float& value, float min, float max, InspectorItemFlags flags);
    InspectorEditState SliderInt32(const char* name, std::int32_t& value, std::int32_t min, std::int32_t max,
        InspectorItemFlags flags);
    InspectorEditState SliderUInt32(const char* name, std::uint32_t& value, std::uint32_t min, std::uint32_t max,
        InspectorItemFlags flags);
    InspectorEditState SliderVector2(const char* name, Vector2& value, float min, float max, InspectorItemFlags flags);
    InspectorEditState SliderVector3(const char* name, Vector3& value, float min, float max, InspectorItemFlags flags);
    InspectorEditState SliderVector4(const char* name, Vector4& value, float min, float max, InspectorItemFlags flags);

    InspectorEditState ColorRGB(const char* name, Color& value, InspectorItemFlags flags);
    InspectorEditState ColorRGBA(const char* name, Color& value, InspectorItemFlags flags);

    InspectorEditState DropAsset(const char* name, AssetGuid& value, AssetType expectedType, Editor& editor,
        InspectorItemFlags flags);

    // drawElement は InspectorEditState(const char* name, T& element, InspectorItemFlags flags) の形で呼べるもの
    template<class T, class DrawElement>
    InspectorEditState Vector(const char* name, std::vector<T>& value, DrawElement&& drawElement,
        InspectorItemFlags flags);
}
```

| Builderの指定 | 保存する描画 |
| --- | --- |
| 指定なし（`Default`） | `bool`は`Checkbox`、文字列は`InputText`、整数は対応する`InputInt32`／`InputUInt32`。`float`、`Vector2`～`Vector4`、`Quaternion`は対応するDragを速さ`0.1f`で、`Color`は`ColorRGBA`、`HDRColor`は`ColorHDR`、`std::vector<T>`は要素の既定の描画を渡した`Vector`を選ぶ |
| `Drag(float speed = 0.1f)` | 値型に対応するDragを、指定した速さで呼ぶ。`Quaternion`は`DragRotation`を使う |
| `Slider(min, max)` | 値型に対応するSliderを、指定した上下限で呼ぶ。整数の上下限は対応する整数型とし、ベクトルでは全軸に同じfloatの範囲を使う |
| `ColorRGB()`／`ColorRGBA()` | `Color` 用の描画関数を選ぶ。`ColorRGB` は RGB だけを編集して既存の A を保つ。値はリニアで持ち、sRGBのピッカーとの間の変換はこの関数の中で行う。`HDRColor`の`ColorHDR`は、RGBの欄と強さの欄を並べる（[色の扱い](../Graphics/HybridPipeline.md#色の扱い)） |
| `DropAsset(AssetType expectedType)` | `AssetGuid`は`DropAsset`、GUID配列は要素ごとに`DropAsset`を呼ぶ`Vector`を保存する。参照先を開くためのEditorは、Builderが生成時に受け取った参照をlambdaに保存する |
| `Custom(draw)` | 指定された`DrawUIFn<T>`の形のlambdaをそのまま保存する |

`HeaderItem`は`InspectorUI::Header`に名前を渡し、変更なしを返す。

文字列はEnterで確定し、回転は度数のEuler角で操作して`Quaternion`の編集値を返す。同時に操作できる入力欄は1つなので、文字列の入力バッファと回転のEuler作業値は`InspectorUI`の内部で操作中のImGui IDと組にして保持し、同じ入力操作中に引き継ぐ。Drag、Slider、色の継続編集は`InspectorEditState`で操作の継続を知らせる。Clear ModeやAnchor／Pivotの専用UIは値型に合わせたCustomで登録する（Clear Modeは選択肢を覚えたlambdaから`ComboInt32`を呼ぶ）。`DropAsset`は既存の`DrawAssetReference`を使い、右端の`×`で参照を空にできる。編集不可でもMaterialを開く操作は利用できる。Componentの実体参照とGUIDを対応させるアクセスはProperty側で扱う。 [現行の入力欄](../../../Engine/Source/Editor/Panel/InspectorWindow.cpp) ・ [アセット参照欄](../../../Engine/Include/Editor/Panel/AssetReferenceField.h)

### ScriptとMaterialの欄

Scriptの欄（`ScriptFieldValue`）とMaterialの欄（`MaterialPropertyValue`）は、variantの各型を`InspectorUI`の関数に対応させるvisitorだけを持ち、独自のウィジェットを持たない。値の型ごとのウィジェットはComponentのPropertyの既定（`Default`）と同じにし、小数とベクトルはDrag、整数はInput、`bool`は`Checkbox`で編集する。これにより、Component・Script・Materialのどの欄も同じ型なら同じ操作感になる。Materialの`Range`はShaderから得た上下限でSliderを、色はカラーピッカー、Texture参照は`DropAsset`を使う。値の変更と操作の継続は`InspectorEditState`で受け取り、Undoの単位はComponentのPropertyと同じ規則でまとめる。 [Material Editorの編集コマンド](MaterialEditor.md#編集コマンド)

### Camera の Cascade Splits

CameraのCustomは引数のEntityから有効なカスケード数と影の深度範囲を読み、`InspectorUI::Split(name, weights, min, max, unit, flags, rangeLabel)`に渡す。範囲は`Near Clip`から`min(Far Clip, Shadow Distance)`までとする。共通関数は、合計1に正規化された重みの範囲から区間数を得て、帯に割合と深度の目盛りを表示する。重なる目盛りは省略し、帯の下には`Cascade 0`のような見出しと深度範囲を全区間分表示する。境界をドラッグしたら左右の区間だけを更新し、その合計を保つ。

Camera は描画と共通の正規化処理を使い、有効区間に不正な重みがあれば等分として表示する。編集時は元の有効区間の重みの合計に戻し、区間数の範囲外にある成分は保持する。不正な重みを編集した場合は、等分を起点とした有効区間の重みを保存する。Undo／Redo は `cascadeSplits` を値として扱う。 [Shadow Map の分割](../ShadowMap.md#ライトの提出とビューの定数)

### 配列と Material スロット

`Property<std::vector<T>>`は配列全体を一つの編集値として扱う。Builderは`InspectorUI::Vector`に要素用の描画を渡すlambdaを保存する。既定では要素型の既定の描画を使い、Asset種別などウィジェットに付く値は要素用の描画のlambdaが覚える。

`Vector`は受け取った編集用の配列を順に描画し、要素のImGui IDを添字で区別する。全要素に同じ要素用の描画と`flags`を使い、変更があれば同じ添字に書き戻す。途中入力を保持する描画関数は、操作中のImGui IDで要素を区別する。コマンドは更新後の配列をSetterに渡し、Undo／Redoも配列単位で扱う。初版の操作は既存要素の値編集とし、`Append`／`Delete`の契約は必要な用途が出た時点で決める。

MeshRendererのMaterial欄は`std::vector<AssetGuid>`を編集値にし、`.DropAsset(AssetType::Material)`で要素ごとに`DropAsset`を呼ぶ`Vector`を使う。Inspector用のGetterは`GetMaterialReferences()`が返す順序と空スロットを保ち、必要に応じてMeshが使う最大のMaterialSlot番号まで空のGUIDで補う。これで未割り当てのスロットにも値を設定できる。解除は同じ添字のGUIDを空にする操作とし、編集後の配列は`SetMaterialReferences()`に渡す。 [Material参照の読み書き](../../../Engine/Source/API/ECSProcess/MeshRendererAPI.cpp#L59) ・ [SubMeshのMaterialSlot](../../../Engine/Source/Graphics/DX12Backend.cpp#L328)

## 編集と履歴

コマンドはEntityのHandle、項目の識別情報と型付きのアクセス操作、編集値を持つ。描画後に現在の対象を解決し、適用直前と適用後に読んだ実値を記録する。Undo／Redoでは履歴の想定値を確認し、同じSetterまたはメンバー経由で記録した値を適用する。削除を取り消してEntityを再生成したときは、共通履歴のHandle対応表から対象を引き直す。同じドラッグ操作の更新は、描画関数が返す`InspectorEditState`の操作の継続をもとに一つの履歴にまとめる。 [履歴と入力](../Editor.md#履歴と入力) ・ [再展開後のEntityHandle](../Editor.md#再展開後の-entityhandle)

Inspector の UI 状態は Layout 内で扱う。Entity の値の編集はコマンドキューへ送り、Scene へ反映する変更は共通の未保存判定につなぐ。 [未保存の変更と保存](../Editor.md#未保存の変更と保存)

## Transform の Local TRS と Scale Link

標準の Transform 欄は、位置・回転・スケールの表示、編集、Undo／Redo を親基準の Local TRS に統一する。`Transform::localPosition`、`localRotation`、`localScale` を読み、編集と履歴の適用にはそれぞれ `SetLocalPosition`、`SetLocalRotation`、`SetLocalScale` を使う。回転の入力欄は度数の Euler 角で表示し、コマンドでは Local Quaternion を扱う。既存の Local Setter が Local 行列と自身・子孫の World 行列を無効化する。 [Transform の編集](../Transform.md#inspector-の編集)

```cpp
// Engine/Source/Editor/Inspectors/ の .cpp に置く定義
InspectorLayout TransformProcess::BuildInspector(InspectorBuilder builder)
{
    builder.Property<&Transform::localPosition>("Position")
           .Setter(&TransformProcess::SetLocalPosition)
           .Property<&Transform::localRotation>("Rotation")
           .Setter(&TransformProcess::SetLocalRotation)
           .Property<&Transform::localScale>("Scale")
           .Custom([link = ScaleLink{}](EntityHandle, const char* name, Vector3& value,
               InspectorItemFlags flags) mutable
           {
               return DrawScale(name, value, link, flags);
           })
           .Setter(&TransformProcess::SetLocalScale);

    return builder.Build();
}
```

ScaleのXYZ連動はCustomの描画関数で扱う。LinkのON／OFFは、Scale欄のlambdaが値で保持する`ScaleLink`の状態として`DrawScale`が読み書きする。Layoutの生存中は選択Entityが変わってもLink状態を引き継ぐ。Linkの切り替えだけなら値の変更なしを返し、履歴とSceneの未保存判定はEntityのScaleが変わったときに更新する。Scaleを編集したときは、Customが連動後のXYZを一つのLocal `Vector3`として返し、共通の編集コマンドで適用する。LinkがONのときは、操作開始時に取得したXYZに操作軸の変化倍率を掛け、各軸の比率を保つ。操作軸の開始値がゼロの場合は、倍率を求められないため、その軸だけを変更する。

## 実装時の確認項目

- 直接生成、`Add Process`、Scene／Prefab 復元で同じ Component 構成になった Entity に、同じ Process セクションが表示される。Archetype 間移動後の描画と編集には移動先の構成を使う。
- 複数の Component を使う定義と、同じメンバーを複数の Process に置く定義が動作する。保存だけのフィールドと表示だけのプロパティを独立に定義できる。
- 汎用の配列 UI から未割り当ての MaterialSlot を設定・解除できる。Undo／Redo で編集したスロットの値が戻り、他のスロット番号と値が維持される。
- Default、Drag、Slider、Customが引数と属性に従い、ウィジェットを2回選ぶ宣言は定義エラーになる。親を持つEntityのLocal TRSを編集し、保存、Undo／Redoで同じLocal値を確認する。
- ScriptとMaterialの数値欄がComponentと同じDragで編集でき、連続ドラッグが履歴1件になる。
- Editor以外の構成で、Inspectorの定義を持たない下位Systemがビルドできる。
- Link を切り替えると選択変更後も状態を保持し、切り替えだけでは履歴や Scene の未保存判定が増えない。連動ドラッグは Local Scale の一操作として Undo／Redo できる。
