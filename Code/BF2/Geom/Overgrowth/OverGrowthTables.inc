// The overgrowth's material and type tables, its path and its plain fields: the bodies the level's
// Overgrowth.con and the console reach. Included inside namespace geom by OverGrowth.cpp and by the
// Vulkan flavour's overgrowth adapter (Code/RendVk/Adapter/Overgrowth.cpp), which share them
// unchanged; not a translation unit of its own. The including file supplies <cstdarg>, <cstdio>,
// <cstring>, <set>, <string>, Core/StringUtil.h (equalsIgnoreCase) and OverGrowth.h.

namespace {

// The two owner tables and the two "active" cursors the console drives.
//   +0x3C  vector<OverGrowthMaterial>
//   +0x4C  vector<OverGrowthGeometryPair> (0xA0-byte records in the PE)
//   +0xE8  OverGrowthMaterial*  the active material   (setActiveMaterial; addMaterial nulls it)
//   +0xEC  OverGrowthType*      the active type        (setActiveType; OvergrowthType.* act on it)
std::vector<OverGrowthMaterial>& materialTable(OverGrowth* self) { return self->m_materials; }
const std::vector<OverGrowthMaterial>& materialTable(const OverGrowth* self) { return self->m_materials; }
OverGrowthMaterial*& activeMaterial(OverGrowth* self) { return self->m_activeMaterial; }
OverGrowthMaterial* activeMaterial(const OverGrowth* self) { return self->m_activeMaterial; }
OverGrowthType*& activeType(OverGrowth* self) { return self->m_activeType; }
OverGrowthType* activeType(const OverGrowth* self) { return self->m_activeType; }

// std::operator==(const string&, const string&) from MSVCP71 - compare(): same length and the
// same bytes (memcmp over the length).
bool sameString(const std::string& a, const std::string& b)
{
    return a.size() == b.size() && std::memcmp(a.c_str(), b.c_str(), a.size()) == 0;
}

// sub_10074AB0 - the image's printf-into-a-std::string helper, reproduced TU-locally as
// RaShader.cpp, QuadPatch.cpp and NametagManager.cpp already do (internal linkage each). One
// shared 4096-byte buffer, a 0xFFF limit, and an overflow replaced by the fixed warning.
char g_overGrowthFormatBuffer[0x1000];

std::string overGrowthFormatString(const char* format, ...)
{
    va_list args;
    va_start(args, format);
    const int written = ::_vsnprintf(g_overGrowthFormatBuffer, 0xFFF, format, args);
    va_end(args);

    if (written != -1)
        g_overGrowthFormatBuffer[written] = '\0';
    else
        ::sprintf(g_overGrowthFormatBuffer, "%s",
                  "WARNING: The original message was too long for formatString(). \n");
    return std::string(g_overGrowthFormatBuffer);
}

} // anonymous namespace


// Default vegetation-type settings. Material selection is case-insensitive; type selection
// is case-sensitive and may retain an active type from another material.
// PE 0x1015E9A0
OverGrowthType::OverGrowthType()
    : name(), geometry(), probability(1.0f), density(0.0f), rotationScale(0.0f),
      minRadiusToSame(0.0f), minRadiusToOthers(0.0f), normalScale(1.0f), geometryIndex(-1)
{
    randomScale.x = 1.0f;
    randomScale.y = 1.0f;
}

// addMaterial's temporary (100CDFA0..): the name default-constructed and the type vector empty.
// [CHOSEN, not recovered] the id: retail leaves the temporary's +0x1C unwritten (it is overwritten
// the moment the record lands in the table); it is zeroed here so no copy reads an indeterminate
// value.
OverGrowthMaterial::OverGrowthMaterial()
    : name(), id(0), types()
{
}

// Overgrowth.path

// 100C92C0 (12 B): `add ecx, 88h; jmp std::string::operator=` - the only writer of +0x88 in the
// image (its one caller is the path executor 100C5407). A non-empty +0x88 is what opens
// preLoadResources / postLoadResources / render / updateCells (their +0x9C size tests).
void OverGrowth::setPath(const std::string& path)
{
    m_path = path;
}

// 100C92D0 (7 B): `lea eax, [ecx+88h]; retn`.
const std::string& OverGrowth::getPath() const
{
    return m_path;
}

// the material table

// PE 0x100C9E40.
// every material as "<name> [<id>]", backslash-separated, in table order.
std::string OverGrowth::getMaterialList() const
{
    std::string list;
    const std::vector<OverGrowthMaterial>& materials = materialTable(this);
    for (const OverGrowthMaterial* it = materials.data(); it != materials.data() + materials.size(); ++it)
    {
        if (list.size())
            list += "\\";
        list += overGrowthFormatString("%s [%d]", it->name.c_str(), it->id);
    }
    return list;
}

// 100CDEE0 (365 B), read in full. A duplicate ID answers false (the name is not compared). A new
// record is a default-constructed temporary pushed at the end (100D2D90); then ITS id is written,
// then its name, and both cursors are cleared.
bool OverGrowth::addMaterial(const std::string& name, unsigned int id)
{
    std::vector<OverGrowthMaterial>& materials = materialTable(this);
    for (OverGrowthMaterial* it = materials.data(); it != materials.data() + materials.size(); ++it)
    {
        const OverGrowthMaterial material(*it);                            // by value, as shipped
        if (id == material.id)
            return false;
    }

    materials.push_back(OverGrowthMaterial());
    OverGrowthMaterial& added = materials.back();                          // `[this+44h] - 30h`
    added.id = id;                                                         // +0x1C first,
    added.name = name;                                                     // then the name
    activeMaterial(this) = 0;                                              // +0xE8
    activeType(this) = 0;                                                  // +0xEC
    return true;
}

// 100CDE00 (210 B), read in full. Only the active material can be removed. Its types are cleared
// (100CFE80) before the erase moves the tail down over it (100D1A70), destroys the last record
// (100D28B0) and shortens the table; both cursors are then cleared.
bool OverGrowth::removeActiveMaterial()
{
    if (!activeMaterial(this))
        return false;
    std::vector<OverGrowthMaterial>& materials = materialTable(this);
    for (OverGrowthMaterial* it = materials.data(); it != materials.data() + materials.size(); ++it)
    {
        const OverGrowthMaterial material(*it);                            // by value, as shipped
        if (activeMaterial(this) == it)
        {
            activeMaterial(this)->types.clear();
            materials.erase(materials.begin() + (it - materials.data()));
            activeType(this) = 0;
            activeMaterial(this) = 0;
            return true;
        }
    }
    return false;
}

// the first material whose name matches case-INsensitively becomes active. A miss
// changes nothing, and the active type is never touched here.
// PE 0x100C9EE0
void OverGrowth::setActiveMaterial(const std::string& name)
{
    std::vector<OverGrowthMaterial>& materials = materialTable(this);
    for (OverGrowthMaterial* it = materials.data(); it != materials.data() + materials.size(); ++it)
    {
        if (equalsIgnoreCase(it->name, name))                                  // 100C9EF5 sub_10075080
        {
            activeMaterial(this) = it;
            return;
        }
    }
}

// the active material's name, or "" (unk_101DC333) without one.
// PE 0x100C8A00
std::string OverGrowth::getActiveMaterialName() const
{
    const OverGrowthMaterial* const material = activeMaterial(this);
    if (material)
        return material->name;
    return std::string("");
}

// the active material's type table

// the active material's type names ("%s"), backslash-separated; each record copied by
// value first; the end re-read through +0xE8 every pass.
// PE 0x100C9F20
std::string OverGrowth::getTypeList() const
{
    std::string list;
    const OverGrowthMaterial* const material = activeMaterial(this);
    if (material)
    {
        for (const OverGrowthType* it = material->types.data();
             it != activeMaterial(this)->types.data() + activeMaterial(this)->types.size(); ++it)
        {
            const OverGrowthType type(*it);                                // by value, as shipped
            if (list.size())
                list += "\\";
            list += overGrowthFormatString("%s", type.name.c_str());
        }
    }
    return list;
}

// 100CC6A0 (343 B), read in full. Needs an active material; a duplicate name answers false. The new
// record is a default-constructed temporary pushed at the end (100D1950); its name AND geometry are
// both set to the given name; then the previously active type is re-selected by its saved name
// (an empty name when there was none, which setActiveType turns into "no active type").
bool OverGrowth::addType(const std::string& name)
{
    if (!activeMaterial(this))
        return false;
    for (OverGrowthType* it = activeMaterial(this)->types.data();
         it != activeMaterial(this)->types.data() + activeMaterial(this)->types.size(); ++it)
    {
        const OverGrowthType type(*it);                                    // by value, as shipped
        if (sameString(type.name, name))
            return false;
    }

    std::string previous;
    if (activeType(this))
        previous = activeType(this)->name;
    activeMaterial(this)->types.push_back(OverGrowthType());
    OverGrowthType& added = activeMaterial(this)->types.back();            // `[+0E8h]+28h - 5Ch`
    added.name = name;
    added.geometry = name;
    setActiveType(previous);
    return true;
}

// 100CBB30 (130 B), read in full. Needs an active material AND an active type; erases the active
// type from the active material (100D06B0) and clears the type cursor only.
bool OverGrowth::removeActiveType()
{
    if (!activeMaterial(this))
        return false;
    if (!activeType(this))
        return false;
    for (OverGrowthType* it = activeMaterial(this)->types.data();
         it != activeMaterial(this)->types.data() + activeMaterial(this)->types.size(); ++it)
    {
        const OverGrowthType type(*it);
        if (activeType(this) == it)
        {
            std::vector<OverGrowthType>& types = activeMaterial(this)->types;
            types.erase(types.begin() + (it - types.data()));
            activeType(this) = 0;
            return true;
        }
    }
    return false;
}

// 100CA050 (215 B), read in full. The first type of the active material whose name matches
// (case-sensitive) becomes active; no active material, or a miss, nulls the active type.
void OverGrowth::setActiveType(const std::string& name)
{
    OverGrowthMaterial* const material = activeMaterial(this);
    if (material)
    {
        for (OverGrowthType* it = material->types.data();
             it != activeMaterial(this)->types.data() + activeMaterial(this)->types.size(); ++it)
        {
            const OverGrowthType type(*it);                                // by value, as shipped
            if (sameString(type.name, name))
            {
                activeType(this) = it;
                return;
            }
        }
    }
    activeType(this) = 0;
}

// the active type's properties (OvergrowthType.*)
// Every setter: no active type -> nothing; else the field, then `if (+0xA4) this->+0x2C()` - the
// live regeneration, armed only once postLoadResources has set +0xA4 (100CD7AA). Every getter
// without an active type answers 0.0f (flt_101DDE64), "" or (1, 1).

// PE 0x100C8A40
void OverGrowth::setTypeGeometry(const std::string& geometry)
{
    OverGrowthType* const type = activeType(this);
    if (!type)
        return;
    type->geometry = geometry;
    if (m_loaded)
        reload();
}
// PE 0x100C8A70
std::string OverGrowth::getTypeGeometry() const
{
    const OverGrowthType* const type = activeType(this);
    if (type)
        return type->geometry;
    return std::string("");
}

// PE 0x100C8AB0
void OverGrowth::setTypeDensity(float value)
{
    OverGrowthType* const type = activeType(this);
    if (!type)
        return;
    type->density = value;
    if (m_loaded)
        reload();
}
// PE 0x100C8AE0
float OverGrowth::getTypeDensity() const
{
    const OverGrowthType* const type = activeType(this);
    return type ? type->density : 0.0f;
}

// PE 0x100C8B00
void OverGrowth::setTypeNormalScale(float value)
{
    OverGrowthType* const type = activeType(this);
    if (!type)
        return;
    type->normalScale = value;
    if (m_loaded)
        reload();
}
// PE 0x100C8B30
float OverGrowth::getTypeNormalScale() const
{
    const OverGrowthType* const type = activeType(this);
    return type ? type->normalScale : 0.0f;
}

// PE 0x100C8B50
void OverGrowth::setTypeRotationScale(float value)
{
    OverGrowthType* const type = activeType(this);
    if (!type)
        return;
    type->rotationScale = value;
    if (m_loaded)
        reload();
}
// PE 0x100C8B80
float OverGrowth::getTypeRotationScale() const
{
    const OverGrowthType* const type = activeType(this);
    return type ? type->rotationScale : 0.0f;
}

// PE 0x100C8BA0
void OverGrowth::setTypeMinRadiusToSame(float value)
{
    OverGrowthType* const type = activeType(this);
    if (!type)
        return;
    type->minRadiusToSame = value;
    if (m_loaded)
        reload();
}
// PE 0x100C8BD0
float OverGrowth::getTypeMinRadiusToSame() const
{
    const OverGrowthType* const type = activeType(this);
    return type ? type->minRadiusToSame : 0.0f;
}

// PE 0x100C8BF0
void OverGrowth::setTypeMinRadiusToOthers(float value)
{
    OverGrowthType* const type = activeType(this);
    if (!type)
        return;
    type->minRadiusToOthers = value;
    if (m_loaded)
        reload();
}
// PE 0x100C8C20
float OverGrowth::getTypeMinRadiusToOthers() const
{
    const OverGrowthType* const type = activeType(this);
    return type ? type->minRadiusToOthers : 0.0f;
}

void OverGrowth::setTypeRandomScale(Vec2 value)                            // 100C9610, `retn 8`
{
    OverGrowthType* const type = activeType(this);
    if (!type)
        return;
    type->randomScale.x = value.x;                                         // +0x44
    type->randomScale.y = value.y;                                         // +0x48
    if (m_loaded)
        reload();
}
// PE 0x100C9640
Vec2 OverGrowth::getTypeRandomScale() const
{
    const OverGrowthType* const type = activeType(this);
    if (type)
        return type->randomScale;
    Vec2 unit;
    unit.x = 1.0f;                                                         // 3F800000h
    unit.y = 1.0f;
    return unit;
}

// plain fields and small accessors

float OverGrowth::getViewDistanceScale() const { return m_viewDistanceScale; }         // exec 100C60A7
void  OverGrowth::setViewDistanceScale(float scale) { m_viewDistanceScale = scale; }
float OverGrowth::getCloseDistPercentage() const { return m_closeDistPercentage; }     // exec 100C680A
void  OverGrowth::setCloseDistPercentage(float value) { m_closeDistPercentage = value; }
float OverGrowth::getCloseDistFade() const { return m_closeDistFade; }                 // exec 100C690E
void  OverGrowth::setCloseDistFade(float value) { m_closeDistFade = value; }
float OverGrowth::getLodTimer() const { return m_lodTimer; }                           // exec 100C6A12
void  OverGrowth::setLodTimer(float value) { m_lodTimer = value; }
float OverGrowth::getQualityScale() const { return m_qualityScale; }
void  OverGrowth::setQualityScale(float scale) { m_qualityScale = scale; }

// 100C8C40 (13 B) / the editor byte +0xF0. When set, preLoadResources skips the
// isOvergrowth-object adoption (100CC683 -> 100CBC80), the atlas texture collection 100CC1F0 adds
// those objects' "_lod" templates (100CC282), and rebuildCells branches on it (100CAF2A).
void OverGrowth::setEditorEnable(bool enable) { m_editorEnable = enable; }
// PE 0x100C8C50
bool OverGrowth::getEditorEnable() const { return m_editorEnable != 0; }

// 100C92E0 (16 B): +0xF4 (VideoOptions' scale) * +0xC8 (closeDistPercentage) * +0x24 (viewDistance),
// multiplied left to right.
float OverGrowth::getLodDistance() const
{
    return m_qualityScale * m_closeDistPercentage * m_viewDistance;
}

// 100CDC20 (407 B), read in full: a std::set<std::string> of every NON-empty type geometry name
// over every material (index loops), then the set's names in order, backslash-separated.
std::string OverGrowth::getGeometryList() const
{
    std::set<std::string> names;                                           // 100CDC2A sub_100CE890
    const std::vector<OverGrowthMaterial>& materials = materialTable(this);
    for (unsigned int m = 0; m < materials.size(); ++m)
    {
        const OverGrowthMaterial& material = materials[m];
        for (unsigned int t = 0; t < material.types.size(); ++t)
        {
            const OverGrowthType& type = material.types[t];
            if (!type.geometry.empty())                                    // type +0x30, _Mysize
                names.insert(std::string(type.geometry.c_str(), type.geometry.size()));
        }
    }
    std::string list;
    for (std::set<std::string>::const_iterator it = names.begin(); it != names.end(); ++it)
    {
        if (list.size())
            list += "\\";
        list += it->c_str();
    }
    return list;
}
