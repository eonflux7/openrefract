// rend-rewrite M0.7: the bindless table, imported by every shader, and (M2.4) the helpers that
// read vertices through it. Mirrors Gfx/Bindless.cpp: one descriptor set (set 0) that every
// pipeline binds. The four texture arrays share one index space; a texture's index is valid only in
// the array of its view type. Index 0 of every array is a placeholder (an opaque black texel, a
// zeroed buffer, a storage texel whose writes are lost); the table's sampler 0 is linear filtering
// with wrapping. Storage textures (M4.2) have an index space of their own, one index per mip level
// (Device::storageDescriptor), and are written without a declared format: Store a float4 whose
// components the texture's format keeps. They are written only through uniform indices. Indices come from push
// constants or from data in buffers; wrap an index that can differ between invocations of one draw
// in NonUniformResourceIndex.
module bindless;

[[vk::binding(0, 0)]] public Texture2D g_textures2D[];
[[vk::binding(1, 0)]] public Texture2DArray g_textures2DArray[];
[[vk::binding(2, 0)]] public TextureCube g_texturesCube[];
[[vk::binding(3, 0)]] public Texture3D g_textures3D[];
[[vk::binding(4, 0)]] public SamplerState g_samplers[];
// The same samplers again, index for index, as comparison samplers (M6.6): an index whose
// SamplerDesc sets `compare` is read through this binding, with SampleCmp.
[[vk::binding(7, 0)]] public SamplerComparisonState g_compareSamplers[];
[[vk::binding(5, 0)]] public ByteAddressBuffer g_buffers[];
[[vk::binding(6, 0)]] public WTexture2D<float4> g_storage[];
// Binding 8 (M6.11) holds the transient blocks as uniform buffers, one entry per 256 bytes; frame.slang
// declares it with the frame constants' type (g_frames).

// Vertex pulling (M2.4). Geometry lives in the device's pool (Gfx/Device.h, allocate): a vertex
// shader gets a range's buffer index and offset from its push constants or a material record and
// reads its vertices itself, so pipelines have no vertex layouts. Addresses are byte addresses and
// must be multiples of 4, as every element type's size is.
//
// The vertex index: SV_VulkanVertexID is the index read from the index buffer plus drawIndexed's
// vertex offset (the D3D9 base vertex). Slang's SV_VertexID leaves the vertex offset out.

// Where a vertex stream lives: vertex v's element at byte e is at offset + v * stride + e in
// g_buffers[buffer].
public struct VertexStream
{
    public uint buffer;
    public uint offset;
    public uint stride;
}

public uint vertexAddress(VertexStream s, uint vertex, uint element)
{
    return s.offset + vertex * s.stride + element;
}

public float loadFloat1(uint buffer, uint address)
{
    return asfloat(g_buffers[buffer].Load(address));
}

public float2 loadFloat2(uint buffer, uint address)
{
    return asfloat(g_buffers[buffer].Load2(address));
}

public float3 loadFloat3(uint buffer, uint address)
{
    return asfloat(g_buffers[buffer].Load3(address));
}

public float4 loadFloat4(uint buffer, uint address)
{
    return asfloat(g_buffers[buffer].Load4(address));
}

// Element types, the values of Gfx/Resources.h's VertexElement (D3DDECLTYPE, as mesh files store
// them).
public static const uint kElementFloat1 = 0;
public static const uint kElementFloat2 = 1;
public static const uint kElementFloat3 = 2;
public static const uint kElementFloat4 = 3;
public static const uint kElementColour = 4;
public static const uint kElementUbyte4 = 5;
public static const uint kElementShort2 = 6;
public static const uint kElementShort4 = 7;
public static const uint kElementUbyte4n = 8;
public static const uint kElementShort2n = 9;
public static const uint kElementShort4n = 10;
public static const uint kElementUshort2n = 11;
public static const uint kElementUshort4n = 12;
public static const uint kElementUdec3 = 13;
public static const uint kElementDec3n = 14;
public static const uint kElementHalf2 = 15;
public static const uint kElementHalf4 = 16;
public static const uint kElementUnused = 17;

// The four bytes of a word, lowest address first.
float4 bytes4(uint u)
{
    return float4(u & 0xFF, (u >> 8) & 0xFF, (u >> 16) & 0xFF, u >> 24);
}

// The two signed 16-bit halves of a word, lowest address first.
float2 shorts2(uint u)
{
    return float2(int(u << 16) >> 16, int(u) >> 16);
}

float2 ushorts2(uint u)
{
    return float2(u & 0xFFFF, u >> 16);
}

// The three signed 10-bit fields of a word, x in the low bits.
float3 dec3(uint u)
{
    return float3(int(u << 22) >> 22, int(u << 12) >> 22, int(u << 2) >> 22);
}

// One element of type `type` (kElement*) at `address`, as a float4 with the components the type
// lacks set to 0, 0, 0, 1. An unknown type reads as 0, 0, 0, 1. Halves are unpacked from 32-bit
// words (GLSL.std.450 UnpackHalf2x16), so no 16-bit shader types are needed.
public float4 loadElement(uint buffer, uint address, uint type)
{
    const ByteAddressBuffer b = g_buffers[buffer];
    switch (type)
    {
    case kElementFloat1: return float4(asfloat(b.Load(address)), 0.0, 0.0, 1.0);
    case kElementFloat2: return float4(asfloat(b.Load2(address)), 0.0, 1.0);
    case kElementFloat3: return float4(asfloat(b.Load3(address)), 1.0);
    case kElementFloat4: return asfloat(b.Load4(address));
    case kElementColour: return bytes4(b.Load(address)).zyxw / 255.0;
    case kElementUbyte4: return bytes4(b.Load(address));
    case kElementUbyte4n: return bytes4(b.Load(address)) / 255.0;
    case kElementShort2: return float4(shorts2(b.Load(address)), 0.0, 1.0);
    case kElementShort4:
    {
        const uint2 u = b.Load2(address);
        return float4(shorts2(u.x), shorts2(u.y));
    }
    case kElementShort2n: return float4(max(shorts2(b.Load(address)) / 32767.0, -1.0), 0.0, 1.0);
    case kElementShort4n:
    {
        const uint2 u = b.Load2(address);
        return max(float4(shorts2(u.x), shorts2(u.y)) / 32767.0, -1.0);
    }
    case kElementUshort2n: return float4(ushorts2(b.Load(address)) / 65535.0, 0.0, 1.0);
    case kElementUshort4n:
    {
        const uint2 u = b.Load2(address);
        return float4(ushorts2(u.x), ushorts2(u.y)) / 65535.0;
    }
    case kElementUdec3:
    {
        const uint u = b.Load(address);
        return float4(u & 0x3FF, (u >> 10) & 0x3FF, (u >> 20) & 0x3FF, 1.0);
    }
    case kElementDec3n: return float4(max(dec3(b.Load(address)) / 511.0, -1.0), 1.0);
    case kElementHalf2:
    {
        return float4(unpackHalf2x16ToFloat(b.Load(address)), 0.0, 1.0);
    }
    case kElementHalf4:
    {
        const uint2 u = b.Load2(address);
        return float4(unpackHalf2x16ToFloat(u.x), unpackHalf2x16ToFloat(u.y));
    }
    default: return float4(0.0, 0.0, 0.0, 1.0);
    }
}
