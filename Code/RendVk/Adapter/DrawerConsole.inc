// rend-rewrite M3.7: the ObjectDrawer console rows in the Vulkan build. Included by
// Code/BF2/Geom/ObjectGeometryConsole.cpp inside its anonymous namespace, in place of the accessors
// that read and write the drawer's fields; not a translation unit of its own. Retail layer (README,
// Rules). Design: docs/subsystems/renderer/ (M3.7).
//
// The engine adapter (Adapter/Drawer.cpp) has no occluders, culling counters or debug planes, so
// every row reads the value that describes it (no occlusion, no overlay, no planes; the tuning rows
// read the drawer's construction values, which nothing uses), and setting a row logs and changes
// nothing.

void refuse(const char* row)
{
    std::fprintf(stderr, "[rend-vk] adapter: ObjectDrawer.%s is not used by the Vulkan renderer; "
                 "not set\n", row);
    std::fflush(stderr);
}

bool  getUseOcclusion() { return false; }
void  setUseOcclusion(bool) { refuse("useOcclusion"); }
float getCollectPlanesDistance() { return 60.0f; }
void  setCollectPlanesDistance(float) { refuse("collectPlanesDistance"); }
bool  getUseExactTest() { return true; }
void  setUseExactTest(bool) { refuse("useExactTest"); }
float getFaceForwardThreshold() { return 0.0f; }
void  setFaceForwardThreshold(float) { refuse("faceForwardThreshold"); }
bool  getShowCullStats() { return false; }
void  setShowCullStats(bool) { refuse("showCullStats"); }
bool  getDrawDebugPlanes() { return false; }
void  setDrawDebugPlanes(bool) { refuse("drawDebugPlanes"); }
