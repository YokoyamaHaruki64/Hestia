# Scene

`HestiaGame::Scene` で、現在の Scene を参照し、次に読み込む Scene を予約する。

| 操作 | API | 使い方 |
| --- | --- | --- |
| 現在の名前を取得する | `GetCurrentSceneName()` | ファイル名から拡張子を除いた名前を返す |
| 現在のパスを取得する | `GetCurrentScenePath()` | アセットルート相対パスを返す |
| Scene の切り替えを予約する | `LoadScene(path)` | `Scenes/Stage01.scene` のような相対パスを渡す。`true` は要求の受理を表す |

切り替えはフレーム末尾に処理され、復元が成功した時点で現在の Scene が切り替わる。処理前に複数の要求が受理された場合は最後の要求が使われる。現在の名前・パスは `std::string_view` で返り、Scene の復元前は空。切り替え後も以前の文字列が必要なら、切り替え前にコピーしておく。 [Scene の公開ヘッダー](../../GameCore/Include/Facade/GameScene.h) ・ [Scene 切り替えの仕様](../Design/SceneSystem.md)
