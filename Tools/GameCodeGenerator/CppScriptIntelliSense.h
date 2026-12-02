#ifndef _HESTIA_GAME_CPP_SCRIPT_INTELLISENSE_H_
#define _HESTIA_GAME_CPP_SCRIPT_INTELLISENSE_H_

// Scriptの区切りと型指定を、IntelliSenseがC++として解析する際に読み飛ばす。
#define SCRIPT_TYPE(type)
#define HEADER_BEGIN
#define HEADER_END
#define SOURCE_BEGIN
#define SOURCE_END
#define SERIALIZE(...)

#endif // _HESTIA_GAME_CPP_SCRIPT_INTELLISENSE_H_
