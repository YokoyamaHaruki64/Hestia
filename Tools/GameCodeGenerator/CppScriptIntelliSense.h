/*=============================================================================

 File   : CppScriptIntelliSense.h
 Desc   : C++ Scriptの区切りディレクティブをIntelliSense向けに空定義する。

------------------------------------------------------------------------------

 Date   : 2026/11/26
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _CPP_SCRIPT_INTELLI_SENSE_H_
#define _CPP_SCRIPT_INTELLI_SENSE_H_

// Scriptの区切りと型指定を、IntelliSenseがC++として解析する際に読み飛ばす。
#define SCRIPT_TYPE(type)
#define HEADER_BEGIN
#define HEADER_END
#define SOURCE_BEGIN
#define SOURCE_END
#define SERIALIZE(...)

#endif // _CPP_SCRIPT_INTELLI_SENSE_H_
