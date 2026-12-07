# C++ Script

ゲームの `Assets/` 配下に Script 用の `.cpp` を置き、ゲームの `Game.vcxproj` のコンパイル対象に登録する。`H_Script.h` を取り込み、宣言を `HEADER_BEGIN` と `HEADER_END`、実装を `SOURCE_BEGIN` と `SOURCE_END` で囲む。ファイル名と型名が異なる場合や名前空間を明示する場合は、最初に `SCRIPT_TYPE(Gameplay::Player)` のように指定する。ビルド時に GameCodeGenerator が隣接する `.cpp.meta` の GUID を使って型登録を生成する。

フィールドを Scene の保存・復元対象にするには、インスタンスメンバーの直前に `SERIALIZE()` を置く。既定は Inspector で編集可。`InspectorMode::ReadOnly` は表示のみ、`InspectorMode::Hide` は非表示で、いずれも保存・復元の対象になる。Script の型とフィールドの書式は [コード生成](../Design/GameRuntime/CppScript.md) と [フィールドのシリアライズ](../Design/Serialize/ScriptSerialization.md) を参照する。

## コールバック

各コールバックの形は `void 名前(EntityHandle self)`。必要なものだけを実装する。

| コールバック | 呼び出し条件 |
| --- | --- |
| `OnStart` | Script の追加時に一度。可能ならここで必要な Entity や公開 Process を取得する。追加時に `OnEnable` も発生する場合はその後に呼ばれる |
| `FixedUpdate`、`Update`、`LateUpdate` | Entity が Active で Script が有効なとき、対応する ECS の更新後に呼ばれる |
| `OnEnable`、`OnDisable` | Entity の Active と Script の有効状態を組み合わせた実行可否が切り替わったときに呼ばれる |
| `OnDestroy` | Script の削除、Entity の破棄、GameRuntime の終了に伴い一度だけ呼ばれる |

## 他の Script の操作

| 操作 | API |
| --- | --- |
| 登録済みの型を Entity に追加する | `World::AddScript<T>(entity, args...)`。実行中に追加した Script の更新は次のフレームから |
| Entity に付いた型を取得する | `World::GetScript<T>(entity)` |
| 型が付いている Entity を探す | `World::FindEntitiesWithScript<T>()` |
| 実行の有効・無効を切り替える | `World::SetScriptEnabled<T>(entity, enabled)` |
| Entity から型を外す | `World::RemoveScript<T>(entity)` |

追加・取得の戻り値は `ScriptRef<T>`。参照が有効か `if (ref)` で確認してから `ref->` で操作する。参照自体は Storage 内での移動に追従し、削除予約で無効になる。`operator->` が返すポインタの利用は次の Storage 構造変更までとする。 [World の公開ヘッダー](../../GameCore/Include/Runtime/World.h) ・ [ScriptRef の公開ヘッダー](../../GameCore/Include/Runtime/ScriptRef.h) ・ [コールバックと寿命の詳細](../Design/GameRuntime/Script.md)
