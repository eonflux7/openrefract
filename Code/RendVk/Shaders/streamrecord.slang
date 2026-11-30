// rend-rewrite M5.2: the record a transient stream's writer stores (GpuScene/GpuScene.h, StreamTarget):
// the GPU scene's instance record (GpuScene.cpp, InstanceRecord; 240 bytes), with the defaults of an
// instance without baked inputs, joints or texture transforms. Native (README, Rules).
module streamrecord;

public static const uint kStreamInstanceBytes = 240;
// InstanceRecord::flags: culled, casts a shadow, a stream's row.
public static const uint kStreamFlags = 1 | 2 | 8;

public struct StreamInstance
{
    public float4 transform[3];  // the affine transform's columns (it places row vectors):
                                 // world[j] = dot(float4(p, 1), transform[j]), translation in w
    public float4 previous[3];   // the transform the frame before
    public uint mesh;            // StreamTarget::mesh and variant
    public uint variant;
    public uint bakedTexture;    // 0
    public uint bakedSet;        // 0
    public uint bakedChannels;   // 0xFFFFFF: none
    public float opacity;        // 1; below 1 draws blended
    public uint firstJoint;      // 0
    public uint jointCount;      // 0
    public float4 bakedTransform;  // (1, 1, 0, 0)
    public float4 bakedLight;      // 0
    public uint firstTextureTransform;  // 0
    public uint textureTransformCount;  // 0
    public float sunVisibility;  // 1
    public float skyVisibility;  // 1
    public float4 boundsMin;     // w 0: the variant's box placed by the transform
    public float4 boundsMax;
    public float4 cull;          // GpuScene.h, Cull: radius, size, keep distance, fade band
    public uint flags;           // kStreamFlags
    public float3 tint;          // (1, 1, 1): a linear RGB multiplier on the base colour (M5.6)
};

// An instance of `mesh`'s `variant` with the defaults above and `cull`, placed by `transform` now and
// `previous` the frame before.
public StreamInstance streamInstance(uint mesh, uint variant, float4 transform[3], float4 previous[3], float4 cull)
{
    StreamInstance r;
    r.transform = transform;
    r.previous = previous;
    r.mesh = mesh;
    r.variant = variant;
    r.bakedTexture = 0;
    r.bakedSet = 0;
    r.bakedChannels = 0xFFFFFF;
    r.opacity = 1.0;
    r.firstJoint = 0;
    r.jointCount = 0;
    r.bakedTransform = float4(1.0, 1.0, 0.0, 0.0);
    r.bakedLight = float4(0.0, 0.0, 0.0, 0.0);
    r.firstTextureTransform = 0;
    r.textureTransformCount = 0;
    r.sunVisibility = 1.0;
    r.skyVisibility = 1.0;
    r.boundsMin = float4(0.0, 0.0, 0.0, 0.0);
    r.boundsMax = float4(0.0, 0.0, 0.0, 0.0);
    r.cull = cull;
    r.flags = kStreamFlags;
    r.tint = float3(1.0, 1.0, 1.0);
    return r;
}

public void storeStreamInstance(RWByteAddressBuffer buffer, uint row, StreamInstance r)
{
    buffer.Store<StreamInstance>(row * kStreamInstanceBytes, r);
}
