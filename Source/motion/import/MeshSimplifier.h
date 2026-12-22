#pragma once

#include "Scene3D.h"

namespace motion::scene3d {
// Meshes that are one surface as it moves: the same points and faces, each
// time where they then are.
using Poses = std::vector<Mesh>;

// Points at one place in every pose made one, and triangles that come to
// nothing dropped: many formats give each face its own points, which leaves
// a surface in pieces.
void weld(Poses& poses);

// Its small bumps eased away, its size and its open edges kept.
void smooth(Mesh& mesh, int passes);

// Made of fewer triangles, the same ones in every pose, none of them further
// than `error` from where it was. Points nothing uses are dropped, and the
// rest put in the order they are used.
void simplify(Poses& poses, double error, std::size_t mostTriangles);
}
