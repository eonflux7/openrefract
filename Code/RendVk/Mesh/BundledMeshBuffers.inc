// rend-rewrite M3.11: the Vulkan BundledMeshTemplate::buildVertexBuffers, buildIndexBuffer and
// finalizeMaterials. Included by Code/BF2/Geom/BundledMeshTemplate.cpp in place of
// Geom/BundledMeshBuffers.inc; not a translation unit of its own.
//
// The template's geometry goes into the geometry pool in the renderer's own layout (Mesh/Mesh.h),
// not through the D3D9 body's compressed buffer: the retail import (Import/BundledMesh.h) converts
// the file's float vertices, records each material as a part and generates the levels of detail,
// and the materials become standard-surface instances. The template creates no D3D9 vertex or
// index buffer (m_vertexBuffer and m_indexBuffer stay null, which releaseDeviceResources' preload
// tests) and keeps its vertex declaration, as the D3D9 body does. Its compression scales stay the
// identity, the uncompressed path's values, so decompressPosition answers the file's positions.
// Design: docs/subsystems/renderer/ (M3.11).

// PE 0x100E79A0: slot +0xC8.
void BundledMeshTemplate::buildVertexBuffers()
{
    // The declaration MeshTemplate::readGeometry made from the file (a stand-in declaration): where
    // each element sits in the file's vertex.
    ::rendvk::retail::BundledFileLayout layout;
    {
        D3DVERTEXELEMENT9 elements[64];
        UINT n = 64;
        std::memset(elements, 0, sizeof(elements));
        dx9rend::vertexDeclarationD3D(m_vertexDeclaration)->GetDeclaration(elements, &n);
        int texcoords[2] = {-1, -1};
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
            case D3DDECLUSAGE_BLENDINDICES:
                if (e.Type == D3DDECLTYPE_D3DCOLOR || e.Type == D3DDECLTYPE_UBYTE4)
                    layout.blendIndices = offset;
                break;
            case D3DDECLUSAGE_TEXCOORD:
                if (e.Type == D3DDECLTYPE_FLOAT2 && e.UsageIndex < 2)
                    texcoords[e.UsageIndex] = offset;
                break;
            case D3DDECLUSAGE_TANGENT:
                if (e.Type == D3DDECLTYPE_FLOAT3)
                    layout.tangent = offset;
                break;
            default:
                break;
            }
        }
        layout.texcoord0 = texcoords[0];
        layout.texcoord1 = texcoords[1];
    }
    m_compressScale = rendmath::unitScale();
    m_decompressScale = rendmath::unitScale();
    m_uvDecompress = 1;
    ::rendvk::retail::bundledVertices(*this, layout);
    renddx9abi::engineFree(m_vertexData);   // retail leaves the staging pointer dangling
}

// MeshTemplate::buildIndexBuffer's work (PE 0x10191C10), into a pool range: the import records each
// material's range, appends the generated levels and uploads; the source is freed, as there.
void BundledMeshTemplate::buildIndexBuffer()
{
    ::rendvk::retail::bundledIndices(*this, m_indexData, m_indexCount);
    ::renddx9abi::engineFree(m_indexData);
}

// PE 0x100E8C00. The D3D9 body points every material at the D3D9 buffers and fills its Ra block;
// here the import translates the materials instead.
void BundledMeshTemplate::finalizeMaterials()
{
    ::rendvk::retail::bundledMaterials(*this);
}
