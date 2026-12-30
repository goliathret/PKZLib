#include "FitModel.h"

namespace pkzlib::fit
{
size_t Model::VertexCount() const
{
    size_t count = 0;
    for (const Mesh& mesh : meshes)
        count += mesh.vertices.size();
    return count;
}

size_t Model::TriangleCount() const
{
    size_t count = 0;
    for (const Mesh& mesh : meshes)
        count += mesh.triangles.size() / 3;
    return count;
}
} // namespace pkzlib::fit
