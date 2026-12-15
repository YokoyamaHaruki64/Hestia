# Process 単位の Inspector

本書は採用する Inspector の設計を定める。現行の実装は Component の保存フィールドから Inspector を組み立て、Transform を World TRS で編集する。

## 定義と登録

Component はデータと保存対象を宣言する。Process は `Run` を定義し、関連する設定を表示する場合は `BuildInspector()` を定義する。Inspector の表示対象、表示名、順序、UI 種別、読み書きは Process の定義で決まる。Scene／Prefab の保存対象と読み書きは Component の宣言で決まる。Component の依存先はデータと保存・復元に必要な共通処理に限る。 [Component のシリアライズ](../Serialize/ComponentSerialization.md)

`RegisterProcess<Process>()` は `requires` で ECS が扱える `Run` の型を確認し、`&Process::Run` を既存の ECS 登録へ渡す。登録に成功したら、Editor 構成で `BuildInspector(InspectorBuilder builder)` の有無を判定し、定義があれば初期化時に一度呼ぶ。Process はメソッドチェーンで項目を宣言し、`builder.Build()` で `InspectorLayout` を返す。Editor は登録時に得た `ProcessHandle` と Layout を対応付ける。

`InspectorLayout` は `std::vector<std::unique_ptr<IInspectorItem>>` を宣言順に所有する。`Property<T>` と `HeaderItem` が `IInspectorItem` を実装する。`T` は値型で、項目ごとに表示名、アクセス操作、属性、描画関数とコンテキストを持つ。ひとつの Layout から複数の Component を参照できる。同じメンバーを複数の Process に表示する場合も、各項目が独立した UI 設定を持ち、現在値は同じ Component から取得する。

InspectorはEntityの共通項目（Active・Static〔`StaticTag`、`SetEntityStaticCmd`による親子不変条件の反映と一括Undo / Redo・未保存判定に対応〕・`Name`・`Tag`・`Layer`）をProcessを介さず先頭に置く。次に選択Entityの現在のArchetypeから各Processの所属構成（`IsIncludedIn`判定）に一致する一覧を取得し、Layoutが登録されているProcessをセクションとして表示する（`StaticTag`を付与しても対象Processのセクションは維持される）。セクション順には Editor の表示登録順を使う。`Add Process` には名前付きで登録した Process を並べ、Canvas や UITransform も同じ登録経路を使う。Script と Missing Script の欄は GameRuntime の照会経路を使う。 [Archetype の Process 一覧](../ECS.md#inspector-の-process-一覧) ・ [Process と Script の追加](../Editor.md#process-と-script-の追加)

## Builder の宣言

```cpp
InspectorLayout CameraProcess::BuildInspector(InspectorBuilder builder)
{
    builder.Property<&CameraComponent::m_fov>("Field of View")
           .Header("Shadow")
           .Property<&CameraComponent::m_cascadeCount>("Cascade Count")
           .Slider(1u, 4u)
           .Property<&CameraComponent::m_shadowDistance>("Shadow Distance")
           .DragSpeed(0.1f);

    return builder.Build();
}
```

`Property<&Component::Member>(name)` は編集対象と表示名を登録する。UI 種別の既定値は `Default` とし、現在の汎用描画と同様に値型からウィジェットを選ぶ。`Slider(min, max)` や `Custom(draw)` は現在の Property の描画方法を指定する。`Header(name)` は名前と区切りを描く独立した項目として追加し、`InspectorEditState{}` を返す。値を持たないテキストやボタンも独立した項目として追加できる。World を変更するボタンは共通の編集キューにコマンドを積む。

| 宣言 | 扱い |
| --- | --- |
| `.Property<...>(name).DragSpeed(0.1f)` | `Default` への指定。値型の既定 UI が Drag なら反映する |
| `.Property<...>(name).Slider(min, max).DragSpeed(0.1f)` | Slider を使い、対象外の `DragSpeed` を無効にする |
| `.Property<...>(name).DragSpeed(0.1f).Slider(min, max)` | 最初の UI 固有設定で `Default` が確定するため、後からの UI 種別指定は定義エラーとする |

`Getter(...)`、`Setter(...)`、`ReadOnly()` は UI 種別から独立して指定できる。`ReadOnly` は項目の属性フラグで管理し、描画時の入力可否とコマンド発行に反映する。

## メンバーの解決と描画

`Property<&Component::Member>()` から、`EntityHandle` を受けて `ECSSystem::GetComponent<Component>()` で現在の Component を引き、メンバポインタを適用する解決関数を生成する。Layout はこの関数を保持する。描画とコマンド実行の入口では `GetLiveEntitySlot()` で対象の生存を確認し、Component を取得できる間だけメンバーを借用する。 [Component の取得](../../../Engine/Include/ECS/ECSSystem.h#L208)

型付きの関数ポインタ `T (*getter)(EntityHandle)` と `bool (*setter)(EntityHandle, const T&)` を個別に指定できる。未指定の側はメンバーを直接読み書きする。Getter だけを指定した欄は Getter から読み、書き込みにはメンバーを使う。読み取り専用にする場合は `ReadOnly()` を指定する。検証や更新通知が必要なフィールドには、同じ値型を受け取る既存の Setter を登録する。

UI 種別と宣言順の確認は Builder が担当する。確定した `Property<T>` は描画関数と、その関数に渡す `ctx` を一つ持つ。

```cpp
enum class InspectorItemFlags : std::uint32_t
{
    None = 0,
    ReadOnly = 1,
};

template<class T>
using DrawUIFn = InspectorEditState (*)(const char* name, T& value, void* ctx, InspectorItemFlags flags);
```

`flags` はビットフラグとして扱う。属性を追加するときは `1u << 1`、`1u << 2` のように独立したビットを割り当てる。Property が自身の属性を標準の描画関数や Custom に渡す。`ReadOnly` の場合は描画関数側で値の入力を抑止し、Property もコマンド発行時に編集可否を確認する。Editor の状態による入力の無効化は、パネルの ImGui スコープで扱う。

Builder は描画関数と、対応する設定構造体を指す `ctx` を組にして登録する。標準 UI の設定は Builder が生成し、`Custom(draw, context)` は設定の型を引数から推論して初期値を保持する。Property は `std::unique_ptr<void, void (*)(void*)>` に設定を一つ所有し、登録時に指定した具体型の破棄関数で解放する。描画関数は `ctx` を登録時と同じ型に戻して使う。Slider は範囲を読み、状態を持つ Custom は自身の構造体を読み書きできる。

描画用にほかの値が必要な Custom は、`Custom(draw, context, updateContext)` で `void (*)(EntityHandle, void*)` の更新関数を登録できる。Property は編集値を取得した後で更新関数を呼び、対象 Entity から取得した入力値を `ctx` に準備する。編集コマンドには Property の編集値だけを渡す。

Editor は `IInspectorItem::DrawUI()` を宣言順に呼ぶ。`Property<T>` は現在値のコピーを作り、名前、コピー、保持している `ctx`、`flags` を登録済みの描画関数へ渡す。描画関数はラベルと入力欄を描き、`InspectorEditState` で値の変更と操作の継続を返す。値が変わったときは編集コマンドを予約する。ImGui の入力状態は表示名から独立させ、Entity、Process、項目の組で識別する。選択が変われば途中入力を破棄する。

### InspectorUI の描画関数

標準ウィジェットは `InspectorUI` の関数として、操作と値型ごとに定義する。Builder は値型と UI 種別の組から描画関数を選び、`Property<T>` の `DrawUIFn<T>` に登録する。`Build()` 後は登録済みの関数を直接呼ぶ。Custom も同じシグネチャで Process 側の関数を登録できる。

```cpp
namespace Hestia::InspectorUI
{
    InspectorEditState Header(const char* name);

    InspectorEditState Checkbox(const char* name, bool& value, void* ctx, InspectorItemFlags flags);
    InspectorEditState InputText(const char* name, std::string& value, void* ctx, InspectorItemFlags flags);
    InspectorEditState InputInt32(const char* name, std::int32_t& value, void* ctx, InspectorItemFlags flags);
    InspectorEditState InputUInt32(const char* name, std::uint32_t& value, void* ctx, InspectorItemFlags flags);

    InspectorEditState DragFloat(const char* name, float& value, void* ctx, InspectorItemFlags flags);
    InspectorEditState DragVector2(const char* name, Vector2& value, void* ctx, InspectorItemFlags flags);
    InspectorEditState DragVector3(const char* name, Vector3& value, void* ctx, InspectorItemFlags flags);
    InspectorEditState DragVector4(const char* name, Vector4& value, void* ctx, InspectorItemFlags flags);
    InspectorEditState DragRotation(const char* name, Quaternion& value, void* ctx, InspectorItemFlags flags);

    InspectorEditState SliderFloat(const char* name, float& value, void* ctx, InspectorItemFlags flags);
    InspectorEditState SliderInt32(const char* name, std::int32_t& value, void* ctx, InspectorItemFlags flags);
    InspectorEditState SliderUInt32(const char* name, std::uint32_t& value, void* ctx, InspectorItemFlags flags);
    InspectorEditState SliderVector2(const char* name, Vector2& value, void* ctx, InspectorItemFlags flags);
    InspectorEditState SliderVector3(const char* name, Vector3& value, void* ctx, InspectorItemFlags flags);
    InspectorEditState SliderVector4(const char* name, Vector4& value, void* ctx, InspectorItemFlags flags);

    InspectorEditState ColorRGB(const char* name, Color& value, void* ctx, InspectorItemFlags flags);
    InspectorEditState ColorRGBA(const char* name, Color& value, void* ctx, InspectorItemFlags flags);

    InspectorEditState DropAsset(const char* name, AssetGuid& value, void* ctx, InspectorItemFlags flags);

    template<class T, DrawUIFn<T> DrawElement>
    InspectorEditState Vector(const char* name, std::vector<T>& value, void* ctx, InspectorItemFlags flags);
}
```

| Builder の指定 | 登録する描画関数と設定 |
| --- | --- |
| `Default` | `bool` は `Checkbox`、文字列は `InputText`、整数は対応する `InputInt32`／`InputUInt32`。`float`、`Vector2`～`Vector4`、`Quaternion` は対応する Drag、`Color` は `ColorRGBA`、`std::vector<T>` は要素の既定描画を固定した `Vector` を選ぶ |
| `Drag` | 値型に対応する Drag を登録し、`ctx` にドラッグ速度を持つ。`Default` で Drag が選ばれた項目にも `DragSpeed` を反映する |
| `Slider(min, max)` | 値型に対応する Slider を登録し、`ctx` に上下限を持つ。整数の上下限は対応する整数型とし、ベクトルでは全軸に同じ float の範囲を使う |
| `ColorRGB()`／`ColorRGBA()` | `Color` 用の描画関数を選ぶ。`ColorRGB` は RGB だけを編集して既存の A を保つ |
| アセット参照欄 | `AssetGuid` は `DropAsset`、GUID 配列は `Vector<AssetGuid, &DropAsset>` を登録する。`ctx` には対象の `AssetType`、解除可否と参照先を開くための Editor への参照を持つ |
| `Custom(draw, context)` | 指定された `DrawUIFn<T>` とコンテキストを登録する |

Builder は、対応する値型と UI 種別の組の描画関数を登録する。値型に対応しない UI 種別の指定は定義エラーとし、UI 種別に対応しない個別設定は無効とする。`HeaderItem` は `InspectorUI::Header` に名前を渡し、変更なしを返す。

文字列は Enter で確定し、回転は度数の Euler 角で操作して `Quaternion` の編集値を返す。文字列の入力バッファと回転の Euler 作業値は同じ入力操作中に引き継ぐ。Drag、Slider、色の継続編集は `InspectorEditState` で操作の継続を知らせる。Clear Mode や Anchor／Pivot の専用 UI は値型に合わせた Custom で登録する。`DropAsset` は既存の `DrawAssetReference` を使い、編集不可でも Material を開く操作は利用できる。Component の実体参照と GUID を対応させるアクセスは Property 側で扱う。 [現行の入力欄](../../../Engine/Source/Editor/Panel/InspectorWindow.cpp) ・ [アセット参照欄](../../../Engine/Include/Editor/Panel/AssetReferenceField.h)

### Camera の Cascade Splits

Camera の Custom は描画直前に有効なカスケード数と影の深度範囲を取得し、`InspectorUI::Split(name, weights, min, max, unit, flags, rangeLabel)` に渡す。範囲は `Near Clip` から `min(Far Clip, Shadow Distance)` までとする。共通関数は、合計1に正規化された重みの範囲から区間数を得て、帯に割合と深度の目盛りを表示する。重なる目盛りは省略し、帯の下には `Cascade 0` のような見出しと深度範囲を全区間分表示する。境界をドラッグしたら左右の区間だけを更新し、その合計を保つ。

Camera は描画と共通の正規化処理を使い、有効区間に不正な重みがあれば等分として表示する。編集時は元の有効区間の重みの合計に戻し、区間数の範囲外にある成分は保持する。不正な重みを編集した場合は、等分を起点とした有効区間の重みを保存する。Undo／Redo は `m_cascadeSplits` を値として扱う。 [Shadow Map の分割](../ShadowMap.md#ライトの提出とビューの定数)

### 配列と Material スロット

`Property<std::vector<T>>` は配列全体を一つの編集値として扱う。Builder は `InspectorUI::Vector<T, DrawElement>` のテンプレート引数に要素用の描画関数を指定する。既定では要素型の描画関数を使い、Asset 種別などの設定が必要な場合は Property の `ctx` に持たせる。

`Vector` は受け取った編集用の配列を順に描画し、要素の ImGui ID を添字で区別する。全要素の描画に同じ `ctx` と `flags` を渡し、変更があれば同じ添字に書き戻す。途中入力を保持する描画関数は、操作中の ImGui ID で要素を区別する。コマンドは更新後の配列を Setter に渡し、Undo／Redo も配列単位で扱う。初版の操作は既存要素の値編集とし、`Append`／`Delete` の契約は必要な用途が出た時点で決める。

MeshRenderer の Material 欄は `std::vector<AssetGuid>` を編集値にし、`Vector<AssetGuid, &DropAsset>` を `AssetType::Material` の設定で使う。Inspector 用の Getter は `GetMaterialReferences()` が返す順序と空スロットを保ち、必要に応じて Mesh が使う最大の MaterialSlot 番号まで空の GUID で補う。これで未割り当てのスロットにも値を設定できる。解除は同じ添字の GUID を空にする操作とし、編集後の配列は `SetMaterialReferences()` に渡す。 [Material 参照の読み書き](../../../Engine/Source/API/ECSProcess/MeshRendererAPI.cpp#L59) ・ [SubMesh の MaterialSlot](../../../Engine/Source/Graphics/DX12Backend.cpp#L328)

## 編集と履歴

コマンドは Entity の Handle、項目の識別情報と型付きのアクセス操作、編集値を持つ。描画後に現在の対象を解決し、適用直前と適用後に読んだ実値を記録する。Undo／Redo では履歴の想定値を確認し、同じ Setter またはメンバー経由で記録した値を適用する。削除を取り消して Entity を再生成したときは、共通履歴の Handle 対応表から対象を引き直す。同じドラッグ操作の更新は一つの履歴にまとめる。 [履歴と入力](../Editor.md#履歴と入力) ・ [再展開後の EntityHandle](../Editor.md#再展開後の-entityhandle)

Inspector の UI 状態は Layout 内で扱う。Entity の値の編集はコマンドキューへ送り、Scene へ反映する変更は共通の未保存判定につなぐ。 [未保存の変更と保存](../Editor.md#未保存の変更と保存)

## Transform の Local TRS と Scale Link

標準の Transform 欄は、位置・回転・スケールの表示、編集、Undo／Redo を親基準の Local TRS に統一する。`Transform::m_localPosition`、`m_localRotation`、`m_localScale` を読み、編集と履歴の適用にはそれぞれ `SetLocalPosition`、`SetLocalRotation`、`SetLocalScale` を使う。回転の入力欄は度数の Euler 角で表示し、コマンドでは Local Quaternion を扱う。既存の Local Setter が Local 行列と自身・子孫の World 行列を無効化する。 [Transform の編集](../Transform.md#inspector-の編集)

```cpp
InspectorLayout TransformProcess::BuildInspector(InspectorBuilder builder)
{
    builder.Property<&Transform::m_localPosition>("Position")
           .Setter(&TransformAPIImpl::SetLocalPosition)
           .Property<&Transform::m_localRotation>("Rotation")
           .Setter(&TransformAPIImpl::SetLocalRotation)
           .Property<&Transform::m_localScale>("Scale")
           .Custom(&DrawScale, ScaleLinkContext{})
           .Setter(&TransformAPIImpl::SetLocalScale);

    return builder.Build();
}
```

Scale の XYZ 連動は Custom の描画関数で扱う。Link の ON／OFF は、その Scale 欄が持つ `ctx` の状態として Custom が読み書きする。Layout の生存中は選択 Entity が変わっても Link 状態を引き継ぐ。Link の切り替えだけなら値の変更なしを返し、履歴と Scene の未保存判定は Entity の Scale が変わったときに更新する。Scale を編集したときは、Custom が連動後の XYZ を一つの Local `Vector3` として返し、共通の編集コマンドで適用する。Link が ON のときは、操作開始時に取得した XYZ に操作軸の変化倍率を掛け、各軸の比率を保つ。操作軸の開始値がゼロの場合は、倍率を求められないため、その軸だけを変更する。

## 実装時の確認項目

- 直接生成、`Add Process`、Scene／Prefab 復元で同じ Component 構成になった Entity に、同じ Process セクションが表示される。Archetype 間移動後の描画と編集には移動先の構成を使う。
- 複数の Component を使う定義と、同じメンバーを複数の Process に置く定義が動作する。保存だけのフィールドと表示だけのプロパティを独立に定義できる。
- 汎用の配列 UI から未割り当ての MaterialSlot を設定・解除できる。Undo／Redo で編集したスロットの値が戻り、他のスロット番号と値が維持される。
- Default、Slider、Custom が宣言順と属性に従う。親を持つ Entity の Local TRS を編集し、保存、Undo／Redo で同じ Local 値を確認する。
- Link を切り替えると選択変更後も状態を保持し、切り替えだけでは履歴や Scene の未保存判定が増えない。連動ドラッグは Local Scale の一操作として Undo／Redo できる。
