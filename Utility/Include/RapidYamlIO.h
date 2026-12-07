/*=============================================================================

 File   : RapidYamlIO.h
 Desc   : RapidYAML のツリーをファイル出力のストリームへ書き込む。

------------------------------------------------------------------------------

 Date   : 2026/12/04
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _RAPID_YAML_IO_H_
#define _RAPID_YAML_IO_H_

#include <iosfwd>

namespace Hestia
{
    /// @brief WinFileSystem の writer として、context の ryml::Tree を YAML へ出力する。
    bool WriteYaml(std::ostream& output, const void* context);
}

#endif // _RAPID_YAML_IO_H_
