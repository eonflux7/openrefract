// rend-rewrite M0.7: the bindless table, imported by every shader. Mirrors Gfx/Bindless.cpp: one
// descriptor set (set 0) that every pipeline binds. The four texture arrays share one index space;
// a texture's index is valid only in the array of its view type. Index 0 of every array is a
// placeholder (an opaque black texel, a zeroed buffer); the table's sampler 0 is linear filtering
// with wrapping. Indices come from push constants or from data in buffers; wrap an index that can
// differ between invocations of one draw in NonUniformResourceIndex.
module bindless;

[[vk::binding(0, 0)]] public Texture2D g_textures2D[];
[[vk::binding(1, 0)]] public Texture2DArray g_textures2DArray[];
[[vk::binding(2, 0)]] public TextureCube g_texturesCube[];
[[vk::binding(3, 0)]] public Texture3D g_textures3D[];
[[vk::binding(4, 0)]] public SamplerState g_samplers[];
[[vk::binding(5, 0)]] public ByteAddressBuffer g_buffers[];
