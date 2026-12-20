# Script のシリアライズ

`.scene` は Entity にアタッチした Script の型 GUID と、フィールドの既定値との差分を保存する。GameCore が Script 実体と型ごとのフィールド定義を管理し、Engine が `.scene` の読み書きと Inspector への値の受け渡しを担当する。

[Scene の保存・読み込み](SceneSerialization.md) ・ [Script の型登録と寿命](../GameRuntime/Script.md)

## 保存値と型登録

フィールドの現在値は GameCore の Script 実体にある。フィールド名は同じ Script 型の中で一意とする。値の型と変換規則は [Component のシリアライズ](ComponentSerialization.md#メモリ上の保存データ) と共用する。

| 所有者 | データ |
| --- | --- |
| GameRuntime | 既存の GUID 索引で型の Storage を引く |
| ScriptStorage | Entity ごとの Script 実体と、型のクラス名を持つ。保存フィールドがある型は `Read`、`ReadAll`、`Write` の関数ポインタも持つ |
| Engine | Entity ごとの Script 型 GUID とフィールド名・値の組を `.scene` で読み書きする |

生成された型登録は GUID に加えて C++ のクラス名を GameRuntime に渡す。フィールドを保存する型は Scene 復元に使う `T{}` で構築できるものとする。ゲーム開始時の処理は `OnStart` が担う。 [生成された型登録](../GameRuntime/CppScript.md#生成物とscript登録)

## フィールド宣言とコード生成

`HEADER_BEGIN` 内で、保存する Script のインスタンスメンバーの直前に `SERIALIZE(...)` を置く。同じ行か直前の行に書ける。IntelliSense は空の可変引数マクロとして読み飛ばす。GameCodeGenerator は直後の宣言からフィールド名を取得し、括弧内の引数を表示設定の初期化子に順に渡す。初版は一つの宣言に一つのメンバーを書く。属性の追加と引数の型検査は C++ 側の表示設定で扱う。 [C++ Script の入力形式](../GameRuntime/CppScript.md#入力形式)

`SERIALIZE()` の既定は `InspectorMode::Editable` とする。`InspectorMode::ReadOnly` で表示のみ、`InspectorMode::Hide` で非表示にする。どの設定でも Scene 保存と復元の対象に含める。

```cpp
class RotateTransformScript
{
private:
    SERIALIZE() float m_speed = 90.0f;

    SERIALIZE(InspectorMode::Hide)
    Vector3 m_axis{ 0.0f, 1.0f, 0.0f };
};
```

Generator は `SERIALIZE(...)` を取り除き、保存対象フィールドを持つクラスの末尾に `private:` と読み書きの宣言を生成する。型引数を持たない `SerializeController` に、生成した関数へのアクセスを許可する。

生成ソースの `std::unordered_map<std::string_view, std::size_t>` を、フィールド名と宣言順の対応表とする。Generator が宣言順に 0 から番号を割り当て、マップを型ごとに一度構築する。

- `Read(name)` と `Write(name, value)` は `find(name)` で番号を引く。`Read` は `std::optional<ScriptFieldValue>` を返し、名前が見つからなければ `nullopt` とする。`Write` は名前が見つからない場合や値の変換に失敗した場合に `false` を返す。
- `ReadAll()` はマップを一周し、各 `ScriptFieldValue` を結果配列のフィールド番号に対応する位置へ入れる。読み出しには `Read` と同じ番号指定の関数を使う。マップの走査順にかかわらず、結果は宣言順になる。

フィールド番号は生成コード内で使い、Scene と Inspector の操作はフィールド名で指定する。値の変換は既存の `ToSerializedValue` と `FromSerializedValue` を共用する。変換を含む`SerializeFields.h`と値の型`SerializedValue.h`は、EngineのComponentとGameCoreのScript（生成コードを含む）が共有する仕組みとして`Engine/Include/API/`に置く。 [保存フィールドの宣言](ComponentSerialization.md#保存フィールドの宣言)

### Inspector の表示種別

表示種別と `InspectorMode` は、Engine と Game が Editor／Development／Shipping で共用するヘッダーの固定値の列挙型で渡す。Script は `H_Script.h` から `InspectorMode` を使える。生成コードは `InspectorFieldKindOf<T>()` にメンバーの `decltype` を渡し、次の表に従って種別を求める。`SERIALIZE(...)` の引数は `InspectorFieldOptions` を初期化するために使う。初版の設定項目は `InspectorMode` とする。

| 表示種別 | 保存する値 | Inspector の表示 |
| --- | --- | --- |
| `Default` | 既存の `SerializedValue` | 値の型に応じた入力を使う。通常の配列はリストとして表示する |
| `Vector2`／`Vector3`／`Vector4` | `[x, y]`／`[x, y, z]`／`[x, y, z, w]` | 固定長の成分入力 |
| `Quaternion` | `[x, y, z, w]` | 回転の入力 |
| `Color` | `[r, g, b, a]` | `ImGui::ColorEdit4` のカラーピッカー |

値変換の追加対象は `Vector2`、`Vector4`、`Color` とする。表示種別と設定は Inspector の表示に使い、`.scene` は従来のフィールド名と値で保存する。

### RotateTransformScript.generated.h

```cpp
#pragma once

#include "H_Script.h"
#include "Engine/Include/API/ScriptFieldValue.h"
#include <cstddef>
#include <optional>
#include <string_view>
#include <vector>

namespace HestiaGame::Detail
{
    struct SerializeController;
}

class RotateTransformScript
{
private:
    float m_speed = 90.0f;
    Vector3 m_axis{ 0.0f, 1.0f, 0.0f };

    friend struct ::HestiaGame::Detail::SerializeController;
    std::optional<Hestia::ScriptFieldValue> ReadSerializedField(std::string_view name) const;
    std::vector<Hestia::ScriptFieldValue> ReadAllSerializedFields() const;
    bool WriteSerializedField(std::string_view name, const Hestia::SerializedValue& value);
    Hestia::ScriptFieldValue ReadSerializedFieldByIndex(std::string_view name, std::size_t index) const;
};
```

`ScriptFieldValue` は共有ヘッダーに置く。名前、表示種別、表示設定、`SerializedValue` をこの順に持つ。

### RotateTransformScript.generated.cpp

```cpp
#include "RotateTransformScript.generated.h"
#include "Engine/Include/API/SerializeFields.h"
#include <unordered_map>
#include <utility>

namespace
{
    const std::unordered_map<std::string_view, std::size_t> fieldIndices{
        { "m_speed", 0 },
        { "m_axis", 1 },
    };
}

std::optional<Hestia::ScriptFieldValue>
RotateTransformScript::ReadSerializedField(std::string_view name) const
{
    const auto field = fieldIndices.find(name);
    if (field == fieldIndices.end())
        return std::nullopt;

    return ReadSerializedFieldByIndex(field->first, field->second);
}

std::vector<Hestia::ScriptFieldValue> RotateTransformScript::ReadAllSerializedFields() const
{
    std::vector<Hestia::ScriptFieldValue> values(fieldIndices.size());
    for (const auto& [name, index] : fieldIndices)
        values[index] = ReadSerializedFieldByIndex(name, index);

    return values;
}

Hestia::ScriptFieldValue RotateTransformScript::ReadSerializedFieldByIndex(
    std::string_view name, std::size_t index) const
{
    using Hestia::InspectorFieldKindOf;
    using Hestia::InspectorMode;
    using Hestia::SerializeDetail::ToSerializedValue;

    switch (index)
    {
    case 0:
        return { name, InspectorFieldKindOf<decltype(this->m_speed)>(), {},
            ToSerializedValue(this->m_speed) };
    case 1:
        return { name, InspectorFieldKindOf<decltype(this->m_axis)>(),
            { InspectorMode::Hide }, ToSerializedValue(this->m_axis) };
    }
    std::unreachable();
}

bool RotateTransformScript::WriteSerializedField(
    std::string_view name, const Hestia::SerializedValue& value)
{
    const auto field = fieldIndices.find(name);
    if (field == fieldIndices.end())
        return false;

    using Hestia::SerializeDetail::FromSerializedValue;

    switch (field->second)
    {
    case 0:
    {
        std::optional<decltype(this->m_speed)> decoded =
            FromSerializedValue<decltype(this->m_speed)>(value);
        if (decoded)
        {
            this->m_speed = std::move(*decoded);
            return true;
        }
        break;
    }
    case 1:
    {
        std::optional<decltype(this->m_axis)> decoded =
            FromSerializedValue<decltype(this->m_axis)>(value);
        if (decoded)
        {
            this->m_axis = std::move(*decoded);
            return true;
        }
        break;
    }
    }
    return false;
}
```

`ReadSerializedFieldByIndex()` は同じマップから得た番号だけを受け取る。型にフィールドがない場合は、生成ヘッダーにアクセス関数を追加する工程と、生成ソースに対応表と定義を書く工程を省く。

## GameSetup の型登録

`GameSetup.generated.cpp` が呼ぶ `World::RegisterScript<T>()` は、GUID とクラス名を受け取る。保存フィールドがある型は `Read`、`ReadAll`、`Write` の関数ポインタも渡す。以下の `rotateGuid` と `generatorGuid` は、Generator が既存の型登録と同じく `.cpp.meta` から出力する GUID を表す。

```cpp
bool RegisterScripts()
{
    if (!World::RegisterScript<RotateTransformScript>(
        rotateGuid, "RotateTransformScript",
        &Detail::SerializeController::Read<RotateTransformScript>,
        &Detail::SerializeController::ReadAll<RotateTransformScript>,
        &Detail::SerializeController::Write<RotateTransformScript>))
        return false;

    return World::RegisterScript<DebugCubeGenerator>(generatorGuid, "DebugCubeGenerator");
}
```

登録したクラス名と関数ポインタは Storage が型ごとに一組持つ。Controller の各関数は Storage から受け取った実体のポインタを `const T*` または `T*` に戻して、`private` の関数を呼ぶ。手動登録では GUID だけを指定できる。

## 読み出しと書き戻し

`GameRuntimeAPI` のアタッチ照会を `QueryAttachedScripts` に広げ、GUID、クラス名、フィールドをまとめて取得する。単項目の読み書きは `EntityHandle` と Script 型 GUID で実体を指定する。

```cpp
enum class ScriptQueryMode : std::uint8_t
{
    AttachmentsOnly = 0,
    All = 1,
    Overrides = 2
};

using ScriptFieldVisitor = void (*)(void* context, const ScriptFieldValue& field);
using ScriptAttachmentVisitor = void (*)(void* context, EntityHandle entity, AssetGuid scriptGuid,
    std::string_view className, const ScriptFieldValue* fields, std::size_t fieldCount);

struct GameRuntimeAPI
{
    // アタッチ済み Script の情報をまとめて照会する
    bool (*QueryAttachedScripts)(void* runtime, const EntityHandle* entities, std::size_t entityCount,
        ScriptQueryMode mode, void* context, ScriptAttachmentVisitor visitor) = nullptr;

    // 指定したフィールドを一項目ずつ読み書きする
    bool (*ReadScriptField)(void* runtime, EntityHandle entity, AssetGuid scriptGuid,
        std::string_view name, void* context, ScriptFieldVisitor visitor) = nullptr;
    bool (*WriteScriptField)(void* runtime, EntityHandle entity, AssetGuid scriptGuid,
        std::string_view name, const SerializedValue& value) = nullptr;
};
```

| 操作 | 契約 |
| --- | --- |
| `QueryAttachedScripts` | 対象 Entity のアタッチ済み Script ごとに visitor を一回呼ぶ。GUID とクラス名に加え、照会モードに応じたフィールドを宣言順で渡す。フィールドが空でも通知し、件数は 0 とする。照会完了時に `true` を返す |
| `ReadScriptField` | Controller の `Read` で一項目を読み、成功時は visitor を一回呼んで `true` を返す。実体またはフィールドが見つからなければ `false` を返す。Undo 用の現在値の取得に使う |
| `WriteScriptField` | Controller の `Write` で具象型に変換して実体へ書き、成功時は `true` を返す。実体やフィールドが見つからない場合、または変換できない場合は `false` を返す。Inspector のコマンドと Scene 復元が共用する |

`AttachmentsOnly` はアタッチ情報だけを取得する既存用途に使い、GameRuntime は GUID とクラス名を返す。Inspector は毎フレーム、選択中の Entity 一件を `All` で照会し、Controller の `ReadAll` が返すフィールドのうち表示に必要な項目を使う。Scene 保存は対象 Entity の一覧を `Overrides` で一度に照会し、GUID と差分の名前・値を使う。GameRuntime はその照会中に型ごとの既定値を共有する。

`Game.dll` は Engine と同じ SDK 版・ビルド構成で再ビルドし、共通の MSVC／STL 設定を使う。GameRuntime は入力の名前と `const SerializedValue&` を API の呼び出し中だけ借用する。Engine は返されたクラス名、`ScriptFieldValue` とその配列を visitor の実行中だけ借用し、保持する値をその場でコピーする。Script の変更は照会が終わってから行う。 [GameRuntimeAPI](../../../GameCore/Include/API/GameRuntimeAPI.h)

## Scene の保存と復元

Scene 保存時は、GameRuntime が保存対象の Script 型ごとに一時の `T{}` を一度だけ作り、`ReadAll` で比較用の既定値を取得する。一時の実体は値の取得後に破棄し、比較用の値はその保存処理で共有する。各実体の `ReadAll` の結果から差分を取り、Engine が名前・値の組を `.scene` の `fields` に書く。

`scripts` の各項目は`guid` に加えて、既定値との差分を任意の `fields` として持つ。差分が空なら `fields` を省く。従来の GUID だけの項目は、全フィールドを型の既定値で復元する。

```yaml
scripts:
  - guid: 2db48ec9-7a6f-49a2-8c79-73639d0a8572
    fields:
      m_speed: 135.0
```

復元時は既存の `AttachSceneScript` を使い、`.scene` の GUID から引いた型で実体を既定構築する。追加を確定する前の実体に、`fields` の各項目を `WriteScriptField` で反映する。`FlushScripts` で追加を確定し、開始コールバックが必要な場合は Scene 内の全 Script の生成と値の適用を済ませてから呼ぶ。宣言順を変えても同じ名前に復元され、追加されたフィールドには型の既定値が入る。 [Edit／Play の開始と停止](../EditorPlayMode.md#script-の開始と停止)

GUID が未登録なら、対象 Entity と GUID をエラーログに出し、Inspector に `Missing Script` と表示する。フィールド名が存在しない場合や値を型に変換できない場合は、警告を出して残りのフィールドを復元する。Engine は適用できなかった Script やフィールドの保存値を対象 Entity にひも付けて保持し、次の Scene 保存にも書き出す。

登録済みの型でもScriptの付与が失敗した場合（`AttachSceneScript`が`Failed`を返した場合）は、未登録のGUIDと同じく「付けられなかったScript」として保存データを残し、`Error`を記録して他の復元を続ける。Scriptの不具合でSceneの読み込みやEditorを終了させない。 [Sceneの切り替えの失敗](../SceneSystem.md#切り替え)

未登録のScript GUIDは`SceneSystem::GetMissingScriptGuids(entity)`で照会できる。全構成で公開する汎用APIで、Inspectorはこれを使って`Missing Script`を知らせる。
