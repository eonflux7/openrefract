// rend-rewrite M3.12: the Vulkan SkinnedMeshTemplate::buildVertexBuffers, buildIndexBuffer and
// finalizeMaterials. Included by Code/BF2/Geom/SkinnedMeshTemplate.cpp in place of the D3D9
// finalizeMaterials; not a translation unit of its own.
//
// Skinned templates build their D3D9 buffers with MeshTemplate's bodies. Here the geometry goes into
// the geometry pool in the renderer's own layout (Mesh/Mesh.h) instead: the retail import
// (Import/SkinnedMesh.h) converts the file's vertices, remapping each vertex's palette indices into
// its lod's joint list, records each material as a part, generates the levels of detail, and
// translates the materials into standard-surface instances. The template creates no D3D9 vertex or
// index buffer (m_vertexBuffer and m_indexBuffer stay null, so drawShadowMap returns early) and keeps
// its vertex declaration. Design: docs/subsystems/renderer/ (M3.12).

// MeshTemplate::buildVertexBuffers' work, into a pool range; the source is freed, as there.
void SkinnedMeshTemplate::buildVertexBuffers()
{
    // The declaration MeshTemplate::readGeometry made from the file (a stand-in declaration): where
    // each element sits in the file's vertex.
    ::rendvk::retail::SkinnedFileLayout layout;
    {
        D3DVERTEXELEMENT9 elements[64];
        UINT n = 64;
        std::memset(elements, 0, sizeof(elements));
        dx9rend::vertexDeclarationD3D(m_vertexDeclaration)->GetDeclaration(elements, &n);
        for (UINT i = 0; i < n && elements[i].Stream != 255; ++i)
        {
            const D3DVERTEXELEMENT9& e = elements[i];
            const int offset = static_cast<int>(e.Offset);
            switch (e.Usage)
            {
            case D3DDECLUSAGE_POSITION:
                if (e.Type == D3DDECLTYPE_FLOAT3)
                    layout.position = offset;
                break;
            case D3DDECLUSAGE_NORMAL:
                if (e.Type == D3DDECLTYPE_FLOAT3)
                    layout.normal = offset;
                break;
            case D3DDECLUSAGE_BLENDWEIGHT:
                if (e.Type == D3DDECLTYPE_FLOAT1)
                    layout.blendWeight = offset;
                break;
            case D3DDECLUSAGE_BLENDINDICES:
                if (e.Type == D3DDECLTYPE_D3DCOLOR || e.Type == D3DDECLTYPE_UBYTE4)
                    layout.blendIndices = offset;
                break;
            case D3DDECLUSAGE_TEXCOORD:
                if (e.Type == D3DDECLTYPE_FLOAT2 && e.UsageIndex == 0)
                    layout.texcoord0 = offset;
                break;
            case D3DDECLUSAGE_TANGENT:
                if (e.Type == D3DDECLTYPE_FLOAT3)
                    layout.tangent = offset;
                break;
            default:
                break;
            }
        }
    }
    ::rendvk::retail::skinnedVertices(*this, layout);
    ::renddx9abi::engineFree(m_vertexData);
}

// MeshTemplate::buildIndexBuffer's work (PE 0x10191A80), into a pool range: the import records each
// material's range, appends the generated levels and uploads; the source is freed, as there.
void SkinnedMeshTemplate::buildIndexBuffer()
{
    ::rendvk::retail::skinnedIndices(*this, m_indexData, m_indexCount);
    ::renddx9abi::engineFree(m_indexData);
}

// PE 0x1010ED00. The D3D9 body points every material at the D3D9 buffers and fills its Ra block;
// here the import translates the materials instead.
void SkinnedMeshTemplate::finalizeMaterials()
{
    ::rendvk::retail::skinnedMaterials(*this);
}
