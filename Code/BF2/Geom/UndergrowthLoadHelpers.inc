// rend-rewrite M5.6: the undergrowth loader's helpers (UndergrowthSystemLoad.cpp): the tokenizer
// reads, the clamp, the string joins, the heightmap cluster, the file open and the string read. Moved
// unchanged so that both flavours build the same bodies: UndergrowthSystemLoad.cpp includes this in
// its anonymous namespace, and so does the Vulkan flavour's undergrowth adapter
// (Code/RendVk/Adapter/Undergrowth.cpp). Not a translation unit.

// PE 0x100763F0 (listing read: NUL-terminated unsigned-byte compare of the token text with the C string,
// equality only). Case-sensitive token comparison; keyword matching uses a separate rule.
bool tokenEquals(const Token& token, const char* text)
{
    return std::strcmp(token.text.c_str(), text) == 0;
}

// PE 0x10076600 (listing read; callers: 22 sites in the undergrowth loader 0x1014B8F0) / ELF 0x84395F0: the number starting at `token`, consuming its tokens. A sign
// token is glued to the next token; a following "." token glues "." and the token after it (the
// scanner splits "1.5" into "1", ".", "5"). atof of the text, narrowed to float (`fstp dword` then
// `fld dword`, both images).
float tokenizerGetNumber(Token& token)
{
    std::string number(token.text.c_str());
    ++token;
    if (number == "-" || number == "+")
    {
        number += token.text.c_str();
        ++token;
    }
    if (tokenEquals(token, "."))
    {
        ++token;
        number += std::string(".") + token.text.c_str();
        ++token;
    }
    return static_cast<float>(std::atof(number.c_str()));
}

// PE 0x10076720 (listing read; 4 callers in 0x1014B8F0) / ELF 0x84397E0: the sign rule of getNumber, no fraction, atoi.
int tokenizerGetIntNumber(Token& token)
{
    std::string number(token.text.c_str());
    ++token;
    if (number == "-" || number == "+")
    {
        number += token.text.c_str();
        ++token;
    }
    return std::atoi(number.c_str());
}

// Every keyword test builds std::string(keyword) and std::string(token.text.c_str()) and compares
// them case-insensitively (Core's equalsIgnoreCase, the image's shared helper).
bool isKeyword(const Token& token, const char* keyword)
{
    return equalsIgnoreCase(std::string(keyword), std::string(token.text.c_str()));   // sub_10075080
}

// sub_1000ED40 (34 B, __stdcall, `retn 0Ch`): fld low; fld high; fld value; fcomi st,st1;
// fcmovnb st,st1; fcomi st,st2; fcmovb st,st2. The high bound first; an unordered compare sets CF, so
// a NaN comes back as `low`. The answer is re-loaded from its float spill. (Same reading as
// NametagManagerUpdate.inl's nametagClampFloat and ../ug_class's clampRange.)
float clampRange(float value, float low, float high)
{
    if (value >= high)
        value = high;
    if (!(value >= low))
        value = low;
    return value;
}

// std::string operator+(const string&, const char*) / (const string&, const string&) - the shipped
// code inlines MSVCP71's: copy-construct, operator+=, copy the result out. std::string publishes no
// operator+, so these carry the same three steps. [CHOSEN, not recovered] helpers.
std::string concat(const std::string& left, const char* right)
{
    std::string result(left);
    result += right;
    return result;
}

std::string concat(const std::string& left, const std::string& right)
{
    std::string result(left);
    result += right;
    return result;
}

// g_hfeClassManager->getSingleton(std::string("HeightmapCluster")) - ClassManager +0x48, typed in
// both flavours through HfeAbi.h's IClassManager (HostString carrier); the cluster and heightmap
// interfaces are typed in both flavours, as Terrain.cpp and XpLightManager.cpp already call them.
world::IHeightmapCluster* heightmapCluster()
{
    return static_cast<world::IHeightmapCluster*>(static_cast<void*>(
        ::dice::hfe::classManager->getSingleton(renddx9abi::HostString("HeightmapCluster"))));
}

// FileManager +0x18 open(const std::string&, FileMode, FileAccess, unsigned int) - typed in both
// flavours (HostFileAbi.h; EngineFile.cpp is the precedent). The load path uses (2, 0) to read and
// (0, 2) to write.
renddx9abi::HostStream* openFile(const std::string& name, int mode, int access)
{
    return ::dice::hfe::fileManager->open(renddx9abi::makeHostString(name),
                                          static_cast<renddx9abi::HostFileMode>(mode),
                                          static_cast<renddx9abi::HostFileAccess>(access), 0);
}

// sub_101501E0 (182 B, fastcall ecx = stream, edx = string&), read in the instruction stream: a
// signed length, then the characters through a std::vector<char> buffer resize(length, 0)'d
// (0x1014F500 is vector<char>::resize). A length <= 0 empties the string and succeeds; a short read
// empties it and fails. `erase(0, npos)` and `assign(p, n)` are the shipped calls. The callers ignore
// the answer. [INFERRED] name.
bool readString(renddx9abi::HostStream* stream, std::string& text)
{
    int length = 0;
    stream->read(&length, 4);                                                // stream +0x10
    if (length <= 0)
    {
        text = "";                                                           // erase(0, npos)
        return true;
    }
    std::vector<char> buffer;
    buffer.resize(static_cast<unsigned int>(length), 0);
    if (stream->read(&buffer[0], static_cast<unsigned int>(length)) != static_cast<unsigned int>(length))
    {
        text = "";                                                           // erase(0, npos)
        return false;
    }
    text = std::string(&buffer[0], static_cast<unsigned int>(length));      // assign(p, n)
    return true;
}
