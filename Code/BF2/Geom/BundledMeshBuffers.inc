// The bundled template's D3D9 buffer build and material finalization, moved unchanged out of
// Geom/BundledMeshTemplate.cpp (rend-rewrite M3.11), which includes this file in their place. The
// Vulkan build includes Code/RendVk/Mesh/BundledMeshBuffers.inc instead. Not a translation unit
// of its own.

//The declaration rewrite uses packed8 normals even when +192 selects
//packed16 output; this shipped inconsistency is retained. Tangents are written
//unconditionally (the presence flag only controls the stride subtraction).
// PE 0x100E79A0
void BundledMeshTemplate::buildVertexBuffers()
{
    const bool compressed=getCompressVertexData(); bool hasUv1=false,hasTangent=false;
    if(compressed)
    {
        UINT n=16;
        D3DVERTEXELEMENT9* elements=static_cast<D3DVERTEXELEMENT9*>(renddx9abi::engineAlloc(128));
        std::memset(elements,0,128);
        dx9rend::vertexDeclarationD3D(m_vertexDeclaration)->GetDeclaration(elements,&n);   // wrapper +0x08
        const unsigned char normalType=dx9rend::deviceCapsSupportsDeclType(14u)?14:4;   // sub_100013A0(14): DEC3N, else UBYTE4N
        unsigned int removed=0;
        for(unsigned int i=0;i<n&&elements[i].Stream!=255;++i)
        {
            D3DVERTEXELEMENT9& e=elements[i]; e.Offset=static_cast<WORD>(e.Offset-removed);
            switch(e.Usage)
            {
                case D3DDECLUSAGE_POSITION: e.Type=7; removed+=4; break;
                case D3DDECLUSAGE_NORMAL: e.Type=normalType; removed+=8; break;
                case D3DDECLUSAGE_TEXCOORD: if(e.UsageIndex==1) hasUv1=true; e.Type=6; removed+=4; break;
                case D3DDECLUSAGE_TANGENT: hasTangent=true; e.Type=normalType; removed+=8; break;
            }
        }
        void* declaration=dx9rend::vertexDeclarationCreate(elements);
        dx9rend::vertexDeclarationRelease(m_vertexDeclaration); m_vertexDeclaration=declaration;
        renddx9abi::engineFree(elements);
    }
    const float uvScale=static_cast<float>(32766.0/static_cast<double>(getMaxTextureRepeat()));
    if(compressed)
    {
        float x=std::fabs(m_bounds.max.x),y=std::fabs(m_bounds.max.y),z=std::fabs(m_bounds.max.z);
        const float minX=std::fabs(m_bounds.min.x),minY=std::fabs(m_bounds.min.y),minZ=std::fabs(m_bounds.min.z);
        if(x<minX) x=minX; if(y<minY) y=minY; if(z<minZ) z=minZ;   // fcom + `test ah,5; jp`: a NaN keeps the maximum
        const float epsilon=1.1920928955078125e-7f;
        if(x<epsilon) x=epsilon; if(y<epsilon) y=epsilon; if(z<epsilon) z=epsilon;
        const Vec3& one=rendmath::unitScale();
        const float inverseY=one.y/y,inverseZ=one.z/z;
        m_compressScale.x=static_cast<float>((static_cast<double>(one.x)/x)*32766.0);
        m_compressScale.y=inverseY*32766.0f; m_compressScale.z=inverseZ*32766.0f;
        const float inverseQuantization=3.051944077014923e-5f;
        m_decompressScale=Vec3{x*inverseQuantization,y*inverseQuantization,z*inverseQuantization};
        m_uvDecompress=1.0f/uvScale;
    }
    else { m_compressScale=rendmath::unitScale(); m_decompressScale=rendmath::unitScale(); m_uvDecompress=1; }
    const unsigned int oldStride=m_vertexStride;
    if(compressed)
    {
        const unsigned int normalRemoved=4*(m_byte192==0)+4;
        m_vertexStride-=normalRemoved+8; if(hasUv1) m_vertexStride-=4; if(hasTangent) m_vertexStride-=normalRemoved;
    }
    std::string name("BundledMeshTemplate : "); name+=m_name;
    m_vertexBuffer=dx9rend::createVertexBuffer(dx9rend::g_bufferManager,m_vertexCount,m_vertexStride,name,8);
    unsigned short* target=static_cast<unsigned short*>(dx9rend::vertexBufferLock(m_vertexBuffer,0,m_vertexCount,0));
    if(target)
    {
        if(compressed)
        {
            const unsigned int tangentOffset=hasUv1?44:36;
            for(unsigned int i=0;i<m_vertexCount;++i)
            {
                const char* source=static_cast<const char*>(m_vertexData)+i*oldStride;
                const float* f=reinterpret_cast<const float*>(source);
                const double px=static_cast<double>(m_compressScale.x)*f[0];
                const float py=f[1]*m_compressScale.y,pz=f[2]*m_compressScale.z;
                const float u0=uvScale*f[7],v0=uvScale*f[8],u1=uvScale*f[9],v1=uvScale*f[10];
                *target++=static_cast<unsigned short>(static_cast<__int64>(std::floor(px+0.5)));
                *target++=static_cast<unsigned short>(static_cast<__int64>(std::floor(static_cast<double>(py)+0.5)));
                *target++=static_cast<unsigned short>(static_cast<__int64>(std::floor(static_cast<double>(pz)+0.5))); *target++=1;
                if(m_byte192)
                {
                    for(unsigned int c=3;c<6;++c) *target++=static_cast<unsigned short>(static_cast<__int64>(static_cast<double>(f[c])*32767.0));
                    *target++=1;
                }
                else { *reinterpret_cast<unsigned int*>(target)=dx9rend::Ra::packVertexNormal(f+3); target+=2; }
                *reinterpret_cast<unsigned int*>(target)=*reinterpret_cast<const unsigned int*>(source+24); target+=2;
                *target++=static_cast<unsigned short>(static_cast<__int64>(u0)); *target++=static_cast<unsigned short>(static_cast<__int64>(v0));
                if(hasUv1) { *target++=static_cast<unsigned short>(static_cast<__int64>(u1)); *target++=static_cast<unsigned short>(static_cast<__int64>(v1)); }
                const float* tangent=reinterpret_cast<const float*>(source+tangentOffset);
                if(m_byte192)
                {
                    for(unsigned int c=0;c<3;++c) *target++=static_cast<unsigned short>(static_cast<__int64>(static_cast<double>(tangent[c])*32767.0));
                    *target++=1;
                }
                else { *reinterpret_cast<unsigned int*>(target)=dx9rend::Ra::packVertexNormal(tangent); target+=2; }
            }
        }
        else std::memcpy(target,m_vertexData,m_vertexCount*m_vertexStride);
        dx9rend::vertexBufferUnlock(m_vertexBuffer);
    }
    renddx9abi::engineFree(m_vertexData); //retail leaves the staging pointer dangling
}

//Parameters are the shared 0x150-byte Ra material block at material+10.
// PE 0x100E8C00
void BundledMeshTemplate::finalizeMaterials()
{
    for(unsigned int g=0;g<m_lodCounts.size();++g)
        for(int l=0;l<m_lodCounts[g];++l)
        {
            MaterialList& v=materials(this,g,l);
            for(unsigned int i=0;i<v.size();++i)
            {
                BundledMeshMaterial* m=v[i];
                m->m_vertexBuffer=dx9rend::vertexBufferD3D(m_vertexBuffer);   // wrapper +0x08
                m->m_indexBuffer=dx9rend::indexBufferD3D(m_indexBuffer);      // wrapper +0x08
                m->m_vertexStride=dx9rend::vertexBufferStride(m_vertexBuffer);   // wrapper +0x28
                m->m_primitiveType=m_primitiveType;
                // The block's holders; the `+0xNN` comments are the retail material offsets.
                RaMaterialParameters& p=bundledMeshMaterialParameters(m);
                if(m->m_kind==2) { p.alphaTest.value=1; p.alphaTestRef.value=m->m_state->m_alphaTest?15:127; }   // +0x2C, +0xB4
                if(m->m_kind==1)
                { p.alphaTest.value=1; p.alphaTestRef.value=0; p.alphaBlendEnable.value=1; p.cullMode.value=1; p.depthWrite.value=0; }   // +0x2C +0xB4 +0x1C +0xAC +0x24
                // Unguarded, as shipped.
                const BundledMeshState::TextureList& textures=m->m_state->m_textures;
                assignTexture(p.diffuseMap,textures.data()[0]);                                   // +0xCC
                if(m->m_state->m_normalMap) assignTexture(p.normalMap,textures.data()[1]);        // +0xEC
                if(m->m_state->m_extraMap) assignTexture(p.giMap,textures.data()[textures.size()-1]);   // +0xFC
                p.posUnpack.value[0]=m_decompressScale.x; p.posUnpack.value[1]=m_decompressScale.y;   // +0x138, +0x13C
                p.posUnpack.value[2]=m_decompressScale.z; p.texUnpack.value=m_uvDecompress;           // +0x140, +0x14C
                if(getCompressVertexData())
                {
                    if(slot_0x84()) { p.normalUnpack.value[0]=dx9rend::g_materialCapC; p.normalUnpack.value[1]=dx9rend::g_materialCapD; }   // +0x154, +0x158
                    else { p.normalUnpack.value[0]=dx9rend::g_materialCapScale; p.normalUnpack.value[1]=dx9rend::g_materialCapBias; }
                }
                else { p.normalUnpack.value[0]=1; p.normalUnpack.value[1]=0; }
            }
        }
}
