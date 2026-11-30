// rend-rewrite M5.6: Undergrowth.cfg's read, the statements of UndergrowthSystem::load (PE
// 0x1014B8F0) from the tokenizer's opening to the end of its loop. Moved unchanged so that both
// flavours run the same read: UndergrowthSystemLoad.cpp includes this inside load(), and so does the
// Vulkan flavour's undergrowth adapter (Code/RendVk/Adapter/Undergrowth.cpp) inside its own. It needs
// `levelPath` and the loader's helpers in scope, and returns from load() when the file cannot be
// opened. Not a translation unit.

    Tokenizer tokenizer;
    if (!tokenizer.init(concat(levelPath, "Undergrowth.cfg").c_str()))
        return;

    // Undergrowth.cfg
    // One keyword per step, tested in this order (each through isKeyword except "}", which is
    // the case-sensitive token compare). The current material and type are plain pointers into the
    // vectors: neither is null-tested by the arms that use them (a "Type" before any "Material", or
    // a "Mesh" outside a Type, faults in retail - preserved), and a "Material" does NOT reset the
    // current type.
    UndergrowthMaterial* material = 0;                                       // [ebp-84h]
    UndergrowthType*     type = 0;                                           // [ebp-0Ch]
    {
        // The loop runs to the tokenizer's END token and compares line and column only
        // (Tokenizer.h's operator!=).
        Token token = tokenizer.token(0);
        while (token != tokenizer.token(tokenizer.count()))
        {
            if (isKeyword(token, "Material"))
            {
                // "Material <name> <id> {": the name, a fresh record pushed and taken from the back,
                // the id read (it consumes its token), then the "{" stepped over.
                ++token;
                const std::string name(token.text.c_str());
                ++token;
                m_materials.push_back(UndergrowthMaterial());
                material = &m_materials.back();
                material->name = name;
                material->id = tokenizerGetIntNumber(token);
                ++token;
            }
            else if (isKeyword(token, "Type"))
            {
                // "Type <name> {".
                ++token;
                const std::string name(token.text.c_str());
                ++token;
                ++token;
                material->types.push_back(UndergrowthType());
                type = &material->types.back();
                type->name = name;
            }
            else if (tokenEquals(token, "}"))
            {
                ++token;
                if (type)
                    type = 0;
                else if (material)
                    material = 0;
                else
                    ::renddx9abi::logf("UndergrowthSystem.cpp:489 Error");  // 0x1E9
            }
            else if (isKeyword(token, "GeneralHeight"))
            {
                ++token;
                material->generalHeight = tokenizerGetNumber(token);         // fstp [edx+20h]
            }
            else if (isKeyword(token, "Mesh"))
            {
                ++token;
                type->mesh = token.text.c_str();                             // operator=(const char*)
                ++token;
            }
            else if (isKeyword(token, "Texture"))
            {
                ++token;
                type->texture = token.text.c_str();
                ++token;
            }
            else if (isKeyword(token, "CrossSize") || isKeyword(token, "Size"))
            {
                ++token;
                type->size.x = tokenizerGetNumber(token);                    // fstp [ebx+54h]
                type->size.y = tokenizerGetNumber(token);                    // fstp [ebx+58h]
            }
            else if (isKeyword(token, "RandomSizeScale"))
            {
                ++token;
                type->randomSizeScale.x = tokenizerGetNumber(token);
                type->randomSizeScale.y = tokenizerGetNumber(token);
            }
            else if (isKeyword(token, "SlopeRange"))
            {
                ++token;
                type->slopeRange.x = tokenizerGetNumber(token);
                type->slopeRange.y = tokenizerGetNumber(token);
            }
            else if (isKeyword(token, "Density"))
            {
                // Hex-Rays shows the unclamped value stored; the stream (push 10.0,
                // push 0.01, push v; call; fstp [ebx+6Ch]) stores the clamp's x87 return.
                ++token;
                type->density = clampRange(tokenizerGetNumber(token), 0.01f, 10.0f);
            }
            else if (isKeyword(token, "Variation"))
            {
                ++token;
                type->variation = clampRange(tokenizerGetNumber(token), -1.0f, 1.0f);
            }
            else if (isKeyword(token, "TerrainColorScale"))
            {
                ++token;
                type->terrainColorScale = tokenizerGetNumber(token);
            }
            else if (isKeyword(token, "TypeSwayScale"))
            {
                ++token;
                type->typeSwayScale = tokenizerGetNumber(token);
            }
            else if (isKeyword(token, "Skew"))
            {
                ++token;
                type->skew = tokenizerGetIntNumber(token) != 0;             // setnz
            }
            else if (isKeyword(token, "Material"))
            {
                // Unreachable: the earlier "Material" branch consumes this token.
                // Only loadDat fills this list.
                ++token;
                const int id = tokenizerGetIntNumber(token);
                type->materials.push_back(id);
            }
            else if (isKeyword(token, "ViewDistance"))
            {
                ++token;
                m_viewDistance = tokenizerGetNumber(token);                  // +0x30
            }
            else if (isKeyword(token, "ViewDistanceFadeScale"))
            {
                ++token;
                m_viewDistanceFadeScale = tokenizerGetNumber(token);         // +0x34
            }
            else if (isKeyword(token, "ViewDistanceHeightScale"))
            {
                ++token;
                m_viewDistanceHeightScale = tokenizerGetNumber(token);       // +0x38
            }
            else if (isKeyword(token, "ViewDistanceHeight2Scale"))
            {
                ++token;
                m_viewDistanceHeight2Scale = tokenizerGetNumber(token);      // +0x3C
            }
            else if (isKeyword(token, "ViewDistanceStreamingScale"))
            {
                ++token;
                m_viewDistanceStreamingScale = tokenizerGetNumber(token);    // +0x40
            }
            else if (isKeyword(token, "PatchSubdivide"))
            {
                // Read and discarded (the int is not stored). +0x44 keeps the
                // constructor's 15 whatever the level says; the load reads +0x44 below.
                ++token;
                tokenizerGetIntNumber(token);
            }
            else if (isKeyword(token, "SwaySpeed"))
            {
                ++token;
                m_swaySpeed = tokenizerGetNumber(token);                     // +0x48
            }
            else if (isKeyword(token, "SwaySpeedDiff"))
            {
                ++token;
                m_swaySpeedDiff = tokenizerGetNumber(token);                 // +0x4C
            }
            else if (isKeyword(token, "SwayScale"))
            {
                ++token;
                m_swayScale = tokenizerGetNumber(token);                     // +0x50
            }
            else if (isKeyword(token, "SwayScaleDiff"))
            {
                ++token;
                m_swayScaleDiff = tokenizerGetNumber(token);                 // +0x54
            }
            else if (isKeyword(token, "LightingScale"))
            {
                ++token;
                m_lightingScale = tokenizerGetNumber(token);                 // +0xDC
            }
            else if (isKeyword(token, "AlphaRef"))
            {
                ++token;
                m_alphaRef = tokenizerGetNumber(token);                      // +0x108
            }
            else
            {
                ::renddx9abi::logf("UndergrowthSystem.cpp:625 Unknown token \"%s\"",   // 0x271
                                   token.text.c_str());
                ++token;
            }
        }
    }                                                                        // 0x1014CA04: ~token
