#include "gpu/Renderer.h"
#include "gpu/GlInterop.h"
#include "gpu/RendererInternal.h"

#include <cstddef>

namespace bq::client
{

using namespace rdetail;

bool Renderer::createAvatarResources()
{
    const auto cube = makeCube();
    glGenBuffers(1, &m_cube);
    glBindBuffer(GL_ARRAY_BUFFER, m_cube);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(cube.size() * sizeof(CubeVertex)), cube.data(), GL_STATIC_DRAW);

    glGenBuffers(1, &m_instances);
    glBindBuffer(GL_ARRAY_BUFFER, m_instances);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(sizeof(AvatarInstance) * kMaxAvatarInstances), nullptr, GL_DYNAMIC_DRAW);

    glGenVertexArrays(1, &m_avatarVao);
    glBindVertexArray(m_avatarVao);

    glBindBuffer(GL_ARRAY_BUFFER, m_cube);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(CubeVertex), reinterpret_cast<void*>(offsetof(CubeVertex, pos)));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(CubeVertex), reinterpret_cast<void*>(offsetof(CubeVertex, normal)));

    glBindBuffer(GL_ARRAY_BUFFER, m_instances);
    for (u32 i = 0; i < 4; ++i)
    {
        glEnableVertexAttribArray(2 + i);
        glVertexAttribPointer(2 + i, 4, GL_FLOAT, GL_FALSE, sizeof(AvatarInstance), reinterpret_cast<void*>(static_cast<uintptr_t>(i * 16)));
        glVertexAttribDivisor(2 + i, 1);
    }

    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    return true;
}

} // namespace bq::client
