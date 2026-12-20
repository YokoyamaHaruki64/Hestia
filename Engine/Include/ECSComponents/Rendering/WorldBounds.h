/*=============================================================================

 File   : WorldBounds.h
 Desc   : MeshRenderer のワールド AABB を保持する Cache の Component を定義する。

------------------------------------------------------------------------------

 Date   : 2026/12/20
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _WORLD_BOUNDS_H_
#define _WORLD_BOUNDS_H_

#include <cstdint>

#include "Utility/Include/Math/H_SIMDMath.h"

namespace Hestia
{
    struct Mesh;

    /// @brief Mesh のローカル AABB を World 行列で変換した Cache
    /// @note 書き込みは WorldBoundsProcess だけが行う
    struct WorldBounds
    {
        Vector3 center{};
        Vector3 extents{};                  // 中心からの半幅
        uint32_t transformVersion = 0;      // 計算時の TransformVersion::value。初期値 0 は未計算
        const Mesh* sourceMesh = nullptr;   // 計算時の Mesh。AssetSystem から借用し、差し替えの検出だけに使う
    };
}

#endif // _WORLD_BOUNDS_H_
