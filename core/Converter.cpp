#include "Converter.hpp"

#include <algorithm>
#include <deque>
#include <unordered_map>

#include "Assets.hpp"
#include "Image.hpp"
#include "Output.hpp"

namespace dummyassets {

namespace {

// Left out with everything inside. Inherited classes count, too
constexpr struct {
    const char *cls, *reason;
} UNWANTED[] = {
    { "World", "Map contents" },
    { "Level", "Map contents" },
    { "SequenceObject", "Map contents" },
    { "Model", "Map contents" },
    { "Polys", "Map contents" },
    { "LightMapTexture2D", "Lightmaps" },
    { "ShadowMapTexture2D", "Lightmaps" },
    { "ShadowMap1D", "Lightmaps" },
    { "ShadowMap2D", "Lightmaps" },
    { "NavigationMeshBase", "Map contents" },
    { "ObjectReferencer", "Loader objects" },
    { "ObjectRedirector", "Loader objects" },
    { "Prefab", "Unsupported classes" },
    { "AnimSet", "Unsupported classes" },
    { "AnimSequence", "Unsupported classes" },
    { "MorphTargetSet", "Unsupported classes" },
    { "FracturedStaticMesh", "Unsupported classes" },
    { "Font", "Unsupported classes" },
    { "SoundCue", "Unsupported classes" },
    { "SoundClass", "Unsupported classes" },
    { "SoundNode", "Unsupported classes" },
    { "MaterialFunction", "Material functions without nodes" },
};

// The nodes of materials that the game keeps, because material instances can change them
constexpr const char* PARAMETERS[] = { "MaterialExpressionScalarParameter", "MaterialExpressionVectorParameter",
    "MaterialExpressionTextureSampleParameter", "MaterialExpressionFontSampleParameter", "MaterialExpressionStaticSwitchParameter",
    "MaterialExpressionStaticBoolParameter", "MaterialExpressionStaticComponentMaskParameter", "MaterialExpressionTextureObjectParameter" };

bool isScriptClass(const std::string& cls) {
    return kindOf(cls) != Kind::Unknown || cls == "Function" || cls == "ScriptStruct" || cls == "Enum" || cls == "Const" || cls == "State"
        || cls == "TextBuffer" || cls == "MetaData";
}

// Packages that UDK has as well. The game's version of them has other contents
bool isUdkPackage(const std::string& title) {
    static const std::set<std::string> names = { "enginebuildings", "enginedebugmaterials", "enginefonts", "enginematerials", "enginemeshes",
        "engineproduction", "engineresources", "enginescenes", "enginesounds", "enginevolumetrics", "engine_mi_shaders", "nodebuddies",
        "soundclassesandmodes", "unrealed",
        // The scripts, of which Startup has some as well
        "akaudio", "core", "engine", "gfxui", "projectx", "tagame" };
    const std::string name = lower(title);
    return names.contains(name) || name.starts_with("engine_materialfunctions") || name.starts_with("editor");
}

// Packages of Startup and TAGame that are of no use in maps: collections of items, which are empty, and lists of items,
// paints, editions, bots and DLC, which only have names and settings. ProductSlots is not one of them. It has icons, and
// the assets of car bodies and wheels are based on it
bool isOmitted(const std::string& title) {
    static const std::set<std::string> names = { "bots", "dlcpacks", "introcartemplates", "productpaint", "productsdb", "productspecialedition" };
    const std::string name = lower(title);
    return names.contains(name) || name.starts_with("pack_");
}

// The top level group that an object is in, or null. In the game's packages, it stands for another package
const Object* groupOf(const Package& package, const Object& object) {
    const Object* top = &object;
    while (const Object* up = package.object(top->outer)) {
        top = up;
    }
    return top->index > 0 && top->className == "Package" ? top : nullptr;
}

// With the package. Those that are only a group count as the package that they stand for
std::string fullPath(const Package& package, const Object& o) {
    return package.path(o, !groupOf(package, o));
}

class Converter;

// What the converters of several packages have in common when their groups become packages
struct Split {
    std::unordered_map<std::string, std::pair<Converter*, std::int32_t>> objects;    // what is kept, by keyOf()
    std::map<std::string, std::string> titles;    // of the new packages, by title in lower case
    std::map<std::string, Report> reports;    // by title in lower case
    std::string current;    // the title of the package that gets written, in lower case
};

PartUse useOf(const PartUses& uses, const std::string& title) {
    const auto it = uses.find(title);
    return it == uses.end() ? PartUse::Generate : it->second;
}

class Converter {
public:
    Converter(const Package& p, Schema& s, const Options& o, const KeySet& elsewhere, const PartUses& uses, Report* r, Split* split = nullptr) :
        mPackage(p),
        mSchema(s),
        mOptions(o),
        mElsewhere(elsewhere),
        mUses(uses),
        mReport(r),
        mSplit(split),
        mCaches(o.textureCaches),
        mItems(p.exports.size()) {}

    Bytes run() {
        analyse();
        prepare();
        Output output;
        mOutput = &output;
        reserve(mItems);
        if (!output.exportCount()) {
            return {};
        }
        writeAll(mItems);
        return output.finish(mPackage.guid);
    }

    // The steps for a split. Each one has to be done for all packages before the next one

    void analyse() {
        for (Item& i : mItems) {
            select(i);
        }
        dropInsides();    // before reading: most of the map is not worth a look
        for (Item& i : mItems) {
            if (i.kept) {
                read(i);
            }
        }
        dropInsides();
        pruneGroups();
        for (Item& i : mItems) {
            countDropped(i);
        }
    }

    // If more than one package has an object, the first one counts, together with everything inside
    void enter() {
        const auto add = [&](Item& i) { return mSplit->objects.try_emplace(keyOf(mPackage, *i.object), this, i.object->index).second; };
        const auto assetOf = [&](const Object& o) {
            const Object* asset = &o;
            for (const Object* up = &o; up && up->className != "Package"; up = mPackage.object(up->outer)) {
                asset = up;
            }
            return asset;
        };
        for (Item& i : mItems) {
            if (i.kept && assetOf(*i.object) == i.object && i.object->outer) {
                i.isDuplicate = !add(i);
            }
        }
        for (Item& i : mItems) {
            if (i.kept && assetOf(*i.object) != i.object) {
                i.isDuplicate = item(*assetOf(*i.object)).isDuplicate || !add(i);
            }
            if (i.kept && i.object->className != "Package") {
                const Object* group = groupOf(mPackage, *i.object);
                mSplit->titles.try_emplace(titleOf(i), group->name.str());
                mTitles.insert(titleOf(i));
            }
        }
        for (Item& i : mItems) {
            if (i.kept && !i.isDuplicate && i.object->outer) {
                mGroups[titleOf(i)].push_back(&i);
            }
        }
    }

    const std::set<std::string>& titles() const { return mTitles; }    // of packages that this one has objects for, in lower case

    void prepare() {
        collectMaterials();
        for (Item& i : mItems) {
            if (i.kept && isA(i, "MaterialExpression") && i.object->outer > 0) {
                mParameters[i.object->outer].push_back(&i);
            }
        }
        for (auto& [material, list] : mParameters) {
            for (std::size_t k = 0; k < list.size(); ++k) {
                place(list[k]->properties, 600, static_cast<int>(k) * 160);
            }
        }
    }

    // Of the current package of the split
    void begin(Output& output) {
        mOutput = &output;
        mReport = &mSplit->reports[mSplit->current];
        mUnavailable.clear();
        reserve(mGroups[mSplit->current]);
    }
    void writeCurrent() { writeAll(mGroups[mSplit->current]); }
    Bytes guidOf(const std::string& title) const { return guid(title); }

private:
    struct Item {
        const Object* object = nullptr;
        const Struct* cls = nullptr;
        bool kept = false;
        bool isDuplicate = false;    // in a split: another package has it
        std::string reason;    // why not
        std::int32_t reference = 0;    // in the output
        std::int32_t templateOwner = 0;
        bool component = false;
        Properties properties;
        std::size_t nativeAt = 0;    // where the data after the properties starts
    };

    // ------------------------------------------------------------ what stays

    Item& item(const Object& o) { return mItems[static_cast<std::size_t>(o.index) - 1]; }
    bool isA(const Item& i, const char* cls) { return mSchema.isA(i.cls, cls); }
    static void drop(Item& i, std::string reason) {
        i.kept = false;
        i.reason = std::move(reason);
    }

    void select(Item& i) {
        const Object& o = mPackage.exports[static_cast<std::size_t>(&i - mItems.data())];
        i.object = &o;
        if (mSplit) {
            const std::string group = groupTitle(mPackage, o);
            if (group.empty() || isUdkPackage(group) || isOmitted(group) || useOf(mUses, group) == PartUse::Omit) {
                return drop(i, "");
            }
        }
        const Object* cls = mPackage.object(o.cls);
        if (!o.size) {
            return drop(i, "Empty objects");
        }
        if (!cls || isScriptClass(o.className)) {
            return drop(i, "Script objects");
        }
        for (const Object* up = &o; up; up = mPackage.object(up->outer)) {
            if (up->flags & CLASS_DEFAULT || up->name.text.starts_with("Default__")) {
                return drop(i, "Script objects");
            }
        }
        if (o.className == "Package") {
            i.kept = true;
            return;
        }
        i.cls = mSchema.find(mPackage.path(*cls));
        if (!i.cls) {
            return drop(i, "Classes missing from the Core UPKs");
        }
        for (const Struct* c : mSchema.chain(i.cls)) {
            if (mOptions.drop.contains(lower(c->name))) {
                return drop(i, "Excluded classes");
            }
        }
        for (const auto& [name, reason] : UNWANTED) {
            if (isA(i, name)) {
                return drop(i, reason);
            }
        }
        if (isA(i, "MaterialExpression")
            && std::none_of(std::begin(PARAMETERS), std::end(PARAMETERS), [&](const char* c) { return isA(i, c); })) {
            return drop(i, "Material nodes other than parameters");
        }
        // UDK saves it in maps. There, the collision of another shape could replace the original one in the game
        if (const Object* outer = mPackage.object(o.outer);
            outer && outer->index > 0 && outer->className == "StaticMesh" && mOptions.maxVertices != UNLIMITED) {
            return drop(i, "Collision of placeholder meshes");
        }
        i.kept = true;
    }

    void dropInsides() {
        for (Item& i : mItems) {
            if (i.kept && !outerIsKept(i)) {
                drop(i, "Contents of removed objects");
            }
        }
    }

    bool outerIsKept(const Item& i) {
        for (const Object* up = mPackage.object(i.object->outer); up; up = mPackage.object(up->outer)) {
            if (up->index > 0 && !item(*up).kept) {
                return false;
            }
        }
        return true;
    }

    void pruneGroups() {
        std::vector<bool> used(mItems.size());
        for (const Item& i : mItems) {
            if (i.kept && i.object->className != "Package") {
                for (const Object* up = mPackage.object(i.object->outer); up && up->index > 0; up = mPackage.object(up->outer)) {
                    used[static_cast<std::size_t>(up->index) - 1] = true;
                }
            }
        }
        for (std::size_t k = 0; k < mItems.size(); ++k) {
            if (mItems[k].kept && mItems[k].object->className == "Package" && !used[k]) {
                drop(mItems[k], "Empty groups");
            }
        }
    }

    void countDropped(const Item& i) {
        if (!i.kept && !i.reason.empty()) {
            reportOf(i).dropped[i.reason][i.object->className]++;
        }
    }

    std::string titleOf(const Item& i) const { return groupTitle(mPackage, *i.object); }
    Report& reportOf(const Item& i) { return mSplit ? mSplit->reports[titleOf(i)] : *mReport; }

    template <class Items>
    void reserve(Items& items) {
        for (auto& i : items) {
            if (Item& x = asItem(i); x.kept) {
                x.reference = mOutput->reserve();
            }
        }
    }
    template <class Items>
    void writeAll(Items& items) {
        for (auto& i : items) {
            if (Item& x = asItem(i); x.kept) {
                write(x);
            }
        }
    }
    static Item& asItem(Item& i) { return i; }
    static Item& asItem(Item* i) { return *i; }

    void problem(const Item& i, const std::string& what) {
        reportOf(i).problems.push_back(i.object->className + " " + mPackage.path(*i.object, false) + ": " + what);
    }

    // Everything that has to be known before the first object is written, because references go in all directions
    // Returns what follows the properties
    Reader readProperties(Item& i, PropertyReader::Report report) {
        const Object& o = *i.object;
        Reader r = mPackage.reader(o);
        if (o.flags & HAS_STACK) {
            const std::int32_t node = r.i32();
            r.skip(4 + 4 + 2);
            if (r.count()) {
                throw PackageError("unsupported state stack");
            }
            if (node) {
                r.skip(4);
            }
        }
        i.component = isA(i, "Component");
        if (i.component) {
            i.templateOwner = mPackage.reference(r);
        }
        r.skip(4);    // net index
        i.properties = PropertyReader(mPackage, mSchema, std::move(report)).read(r, i.cls);
        i.nativeAt = r.pos();
        return r;
    }

    void read(Item& i) {
        if (i.object->className == "Package") {
            return;
        }
        try {
            const Reader r = readProperties(i, [&](const std::string& what) { problem(i, what); });
            if (r.left() && !rebuilds(i)) {
                drop(i, "Unsupported binary data");
            }
        }
        catch (const PackageError& e) {
            problem(i, e.what());
            drop(i, "Unreadable objects");
        }
    }

    // In maps, the game removes the materials of meshes that get other ones wherever they are placed. The placed objects still
    // have theirs, which are nearly always the ones that belong to the mesh
    void collectMaterials() {
        for (const Item& i : mItems) {
            const bool isStatic = isA(i, "StaticMeshComponent");
            if (!isStatic && !isA(i, "SkeletalMeshComponent")) {
                continue;
            }
            Item placed;    // most of them are part of the map, and were not read
            placed.object = i.object;
            placed.cls = i.cls;
            try {
                readProperties(placed, [](const std::string&) {});
            }
            catch (const PackageError&) {
                continue;
            }
            const std::int32_t mesh = referenceOf(placed.properties, isStatic ? "StaticMesh" : "SkeletalMesh");
            const Property* materials = find(placed.properties, "Materials");
            const auto* list = materials ? std::get_if<std::shared_ptr<Array>>(&materials->value.data) : nullptr;
            if (mesh <= 0 || !list) {
                continue;
            }
            for (std::size_t slot = 0; slot < (*list)->items.size(); ++slot) {
                const Reference* material = std::get_if<Reference>(&(*list)->items[slot].data);
                if (material && alive(material->index) && isMaterial(mPackage.object(material->index))) {
                    ++mPlacedMaterials[{ mesh, slot }][material->index];
                }
            }
        }
    }

    // The most frequent one, or 0. The result is a reference in the output
    std::int32_t placedMaterial(const Item& mesh, std::size_t slot) {
        const auto it = mPlacedMaterials.find({ mesh.object->index, slot });
        if (it == mPlacedMaterials.end()) {
            return 0;
        }
        const auto best = std::max_element(it->second.begin(), it->second.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
        const std::int32_t material = resolve(best->first);
        mReport->notes["Empty material slots of meshes, filled in from objects in the map"] += material != 0;
        return material;
    }

    // Classes whose data after the properties is written anew. For all others there must be none
    bool rebuilds(const Item& i) {
        for (const char* c : { "StaticMesh", "Texture2D", "TextureCube", "TextureRenderTarget2D", "TextureRenderTargetCube", "Material",
                 "MaterialInstance", "StaticMeshComponent", "RB_BodySetup", "AkBank", "SkeletalMesh", "PhysicsAssetInstance" }) {
            if (isA(i, c)) {
                return true;
            }
        }
        return false;
    }

    // ------------------------------------------------------------ references

    // 0 if it is not available in UDK
    std::int32_t resolve(std::int32_t reference) {
        if (!reference) {
            return 0;
        }
        const Object& o = *mPackage.object(reference);
        if (!mSplit && reference > 0) {
            return item(o).reference;
        }
        if (mSplit) {
            const auto found = mSplit->objects.find(keyOf(mPackage, o));
            if (found != mSplit->objects.end() && lower(fullPath(o)).starts_with(mSplit->current + ".")) {
                const auto& [part, index] = found->second;
                return part->mItems[static_cast<std::size_t>(index) - 1].reference;
            }
        }
        if (!alive(reference)) {
            if (mUnavailable.insert(reference).second && o.className != "Package" && reference < 0) {
                mReport->notes["Referenced objects that are neither in this package nor in one with their name, set to None"]++;
            }
            return 0;
        }
        return importObject(o);
    }

    // Something in another package. For an object that is in this one, because it will be in another one after the split
    std::int32_t importObject(const Object& o) {
        const Object* outer = mPackage.object(o.outer);
        std::int32_t up = 0;
        if (outer) {
            up = importObject(*outer);
        }
        else if (o.index > 0 && o.className != "Package") {
            up = mOutput->importObject("Core", "Package", 0, mPackage.title);
        }
        std::string classPackage = o.classPackage;
        if (o.index > 0) {
            const std::string path = o.cls ? mPackage.path(*mPackage.object(o.cls)) : "Core";
            classPackage = path.substr(0, path.find('.'));
        }
        return mOutput->importObject(classPackage, o.className, up, o.name);
    }

    std::string fullPath(const Object& o) const { return dummyassets::fullPath(mPackage, o); }

    // The game's packages contain groups of other packages. Something that is in such a group in yet another package is an
    // import inside of an export. UDK crashes when it reads such an import. Only the script packages always exist, and
    // packages from a split if the object is known to be there
    bool isImportable(std::int32_t reference) const {
        const Object& o = *mPackage.object(reference);
        const Object* group = groupOf(mPackage, o);
        if (!group) {
            const std::string path = lower(fullPath(o));
            return useOf(mUses, path.substr(0, path.find('.'))) != PartUse::Omit;
        }
        return mSchema.hasPackage(group->name.str()) || mElsewhere.contains(keyOf(mPackage, o));
    }

    bool alive(std::int32_t reference) const {
        if (!reference) {
            return false;
        }
        if (!mSplit) {
            return reference < 0 ? isImportable(reference) : mItems[static_cast<std::size_t>(reference) - 1].kept;
        }
        const std::string path = lower(fullPath(*mPackage.object(reference))), title = path.substr(0, path.find('.'));
        return title != path && !isOmitted(title) && useOf(mUses, title) != PartUse::Omit
            && (mSplit->objects.contains(keyOf(mPackage, *mPackage.object(reference))) || isUdkPackage(title)
                || (!groupOf(mPackage, *mPackage.object(reference)) && reference < 0 && !mSplit->titles.contains(title)));
    }

    // A GUID that stays the same each time, so that a package only changes when the game's does
    Bytes guid(const std::string& of) const {
        Writer w;
        for (std::uint64_t seed : { 0xCBF29CE484222325ull, 0x9E3779B97F4A7C15ull }) {
            for (unsigned char c : mPackage.title + "." + of) {
                seed = (seed ^ c) * 0x100000001B3ull;
            }
            w.put(seed);
        }
        return std::move(w.bytes);
    }

    // ------------------------------------------------------------ writing

    void write(Item& i) {
        const Object& o = *i.object;
        Output::Export& e = mOutput->at(i.reference);
        const bool group = o.className == "Package";
        const Object* outer = mPackage.object(o.outer);
        e.cls = resolve(o.cls);
        e.outer = resolve(o.outer);
        e.archetype = resolve(o.archetype);
        e.name = o.name;
        e.flags = LOAD_ALWAYS | (o.flags & (ARCHETYPE | TRANSACTIONAL | PUBLIC | STANDALONE));
        if (group) {
            e.flags = LOAD_ALWAYS | PUBLIC;
        }
        else if (!outer || outer->className == "Package") {
            e.flags |= PUBLIC | STANDALONE;    // an asset, which others can refer to
        }
        else if (mSplit) {
            e.flags |= PUBLIC;    // what referred to it can be in another package now
        }

        if (i.component) {
            e.body.put(resolve(i.templateOwner));
        }
        e.body.putAs<std::int32_t>(-1);    // net index
        if (group) {
            mOutput->name(e.body, {});
        }
        else {
            writeContent(i, e);
        }

        Report::Count& count = mReport->kept[o.className];
        count.objects++;
        count.bytesBefore += o.size;
        count.bytesAfter += e.body.size();
    }

    void writeContent(Item& i, Output::Export& e) {
        clean(i);
        if (isA(i, "StaticMesh")) {
            return writeMesh(i, e);
        }
        if (isA(i, "SkeletalMesh")) {
            return writeSkeletal(i, e);
        }
        if (isA(i, "Texture2D")) {
            return writeTexture(i, e);
        }
        if (isA(i, "Material")) {
            return writeMaterial(i, e);
        }
        if (isA(i, "MaterialInstance")) {    // static switches only matter with the original material
            removeIf(i.properties, [](const Property& p) { return p.name.text == "bHasStaticPermutationResource" || qualitySwitch(p); });
        }
        writeProperties(i, e);
        if (isA(i, "TextureCube") || isA(i, "TextureRenderTarget2D") || isA(i, "TextureRenderTargetCube")) {
            Output::bulk(e, {});    // no source picture
        }
        else if (isA(i, "StaticMeshComponent") || isA(i, "RB_BodySetup")) {
            e.body.putAs<std::int32_t>(0);    // no light maps, no cooked physics
            if (isA(i, "InstancedStaticMeshComponent")) {
                e.body.putAs<std::int32_t>(80, 0);    // no instances. They are only placed in maps
            }
        }
        else if (isA(i, "PhysicsAssetInstance")) {    // pairs of bodies that do not collide: two numbers and a bool each
            Reader r = mPackage.reader(*i.object);
            r.seek(i.nativeAt);
            const std::int32_t pairs = r.count(12);
            e.body.put(pairs);
            e.body.raw(r.take(12 * std::int64_t(pairs)));
        }
    }

    void writeProperties(const Item& i, Output::Export& e) {
        mOutput->properties(e.body, i.properties, [&](std::int32_t r) { return resolve(r); });
    }

    static bool qualitySwitch(const Property& p) {
        return p.name.text == "bHasQualitySwitch" || p.name.text == "bHasHandheldQualityConnection";
    }

    void clean(Item& i) {
        removeIf(i.properties, [&](const Property& p) {
            const std::string& n = p.name.text;
            if (n == "SourceFilePath" || n == "SourceFileTimestamp" || n == "ThumbnailImage") {
                return true;
            }
            if (n == "RawData" && isA(i, "SwfMovie")) {
                return true;    // the whole Flash movie
            }
            // Without a texture, a material does not compile. Without the setting, the node has UDK's default texture
            if (n == "Texture" && p.kind == Kind::Object && isA(i, "MaterialExpression")) {
                return !alive(std::get<Reference>(p.value.data).index);
            }
            // Without pixels, a cube map has to be one without faces
            if (mOptions.maxTexture == NO_PIXELS && isA(i, "TextureCube")
                && (n.starts_with("Face") || n == "SizeX" || n == "SizeY" || n == "NumMips" || n == "bIsCubemapValid")) {
                return true;
            }
            if (p.kind != Kind::Struct || p.tag.text != "ExpressionInput") {
                return false;
            }
            const auto* input = std::get_if<Properties>(&p.value.data);
            return !input || !alive(referenceOf(const_cast<Properties&>(*input), "Expression"));
        });
        // Particle systems cannot handle a gap where something was left out
        if (isA(i, "ParticleSystem") || isA(i, "ParticleEmitter") || isA(i, "ParticleLODLevel")) {
            for (Property& p : i.properties) {
                if (auto* a = std::get_if<std::shared_ptr<Array>>(&p.value.data)) {
                    std::erase_if((*a)->items, [&](const Value& v) {
                        const auto* r = std::get_if<Reference>(&v.data);
                        return r && !alive(r->index);
                    });
                    if (!(*a)->items.empty() && std::holds_alternative<Reference>((*a)->items[0].data)) {
                        (*a)->count = static_cast<std::int32_t>((*a)->items.size());
                    }
                }
            }
        }
    }

    // ------------------------------------------------------------ meshes

    void writeMesh(Item& i, Output::Export& e) {
        Reader r = mPackage.reader(*i.object);
        r.seek(i.nativeAt);
        std::string error;
        MeshSource source = readMesh(mPackage, r, error);
        std::vector<std::int32_t> materials;
        for (Mesh::Section& s : source.mesh.sections) {
            s.material = resolve(s.material);
            if (!s.material) {
                s.material = placedMaterial(i, materials.size());
            }
            materials.push_back(s.material);
        }
        if (materials.empty()) {
            materials.push_back(0);
        }

        Mesh mesh = reduce(i, source.mesh, error, MAX_STATIC_VERTICES);
        const bool isOriginal = !mesh.triangles.empty();
        if (!isOriginal) {
            mesh = mOptions.maxVertices == NO_FACES ? invisibleMesh(source.bounds, materials) : boxMesh(source.bounds, materials);
        }

        const bool keepsCollision = mOptions.maxVertices == UNLIMITED && isOriginal;
        removeIf(i.properties, [&](const Property& p) {
            const std::string& n = p.name.text;
            return n == "LODInfo" || (!keepsCollision && (n == "BodySetup" || n.starts_with("UseSimple"))) || (!isOriginal && n == "LightMapCoordinateIndex");
        });
        if (!isOriginal) {
            i.properties.push_back(makeInt("LightMapCoordinateIndex", 1));
        }
        writeProperties(i, e);
        dummyassets::writeMesh(e, source.bounds, mesh, keepsCollision ? resolve(source.body) : 0, guid(mPackage.path(*i.object, false)));
    }

    // The geometry within the limits, or nothing if there has to be a box or no faces. Moves it out of `original`
    Mesh reduce(const Item& i, Mesh& original, std::string& error, std::size_t most = UNLIMITED) {
        Mesh mesh;
        if (mOptions.maxVertices > 0) {
            if (!original.triangles.empty()) {
                const std::size_t limit = std::min(most, static_cast<std::size_t>(mOptions.maxVertices));
                const bool fits = original.vertices.size() <= limit;
                mesh = fits ? std::move(original) : simplify(original, limit);
                mReport->notes[mesh.triangles.empty() ? "Meshes with too many materials for the vertex limit, replaced with boxes"
                        : fits                       ? "Meshes with all vertices"
                                                     : "Meshes simplified"]++;
            }
            else if (error.empty()) {
                error = "no triangles";
            }
        }
        if (!error.empty()) {
            problem(i, (mOptions.maxVertices > 0 ? "replaced with a box: " : "materials could not be read, one empty slot used instead: ") + error);
        }
        return mesh;
    }

    // The skeleton, the sockets and the list of materials stay the same for each quality
    void writeSkeletal(Item& i, Output::Export& e) {
        Reader r = mPackage.reader(*i.object);
        r.seek(i.nativeAt);
        const auto isOn = [&](const char* name) {
            const Property* p = find(i.properties, name);
            const Bytes* b = p ? std::get_if<Bytes>(&p->value.data) : nullptr;
            return b && !b->empty() && b->front();
        };
        std::string error;
        SkeletalMesh source = readSkeletalMesh(mPackage, r, isOn("bHasVertexColors"), error);
        for (std::size_t slot = 0; slot < source.materials.size(); ++slot) {
            std::int32_t& m = source.materials[slot];
            m = resolve(m);
            if (!m) {
                m = placedMaterial(i, slot);
            }
        }
        const std::size_t vertices = source.mesh.vertices.size();
        Mesh box;
        if (mOptions.maxVertices != NO_FACES) {
            box = skeletalBox(source);
        }
        Mesh mesh = reduce(i, source.mesh, error);
        if (mesh.triangles.empty()) {
            mesh = std::move(box);
        }

        const bool isOriginal = !mesh.vertices.empty() && mesh.vertices.size() == vertices;
        removeIf(i.properties, [&](const Property& p) {
            const std::string& n = p.name.text;
            // The simulation of cloth refers to vertices
            const bool isCloth = p.kind == Kind::Array && !n.starts_with("Clothing") && (n.starts_with("Cloth") || n.starts_with("SoftBody"));
            return n == "PerPolyCollisionBones" || n == "AddToParentPerPolyCollisionBone" || (n == "bHasVertexColors" && !mesh.hasColors)
                || (!isOriginal && (isCloth || n == "NumFreeClothVerts"));
        });
        keepFirstLevel(i.properties);
        const Property* clothing = find(i.properties, "ClothingAssets");
        const auto* assets = clothing ? std::get_if<std::shared_ptr<Array>>(&clothing->value.data) : nullptr;
        writeProperties(i, e);
        writeSkeletalMesh(*mOutput, e, source, mesh, assets ? (*assets)->count : 0);
    }

    // UDK expects one entry for each level of detail
    static void keepFirstLevel(Properties& list) {
        Property* info = find(list, "LODInfo");
        auto* levels = info ? std::get_if<std::shared_ptr<Array>>(&info->value.data) : nullptr;
        if (!levels || (*levels)->items.empty() || !std::holds_alternative<Properties>((*levels)->items[0].data)) {
            removeIf(list, [](const Property& p) { return p.name.text == "LODInfo"; });
            list.push_back(makeArray("LODInfo", { Value { Properties {} } }));
            return;
        }
        (*levels)->items.resize(1);
        (*levels)->count = 1;
        // Triangles are not sorted. There still has to be an entry for each section
        auto* sorting = find(std::get<Properties>((*levels)->items[0].data), "TriangleSortSettings");
        if (auto* settings = sorting ? std::get_if<std::shared_ptr<Array>>(&sorting->value.data) : nullptr) {
            for (Value& v : (*settings)->items) {
                if (auto* setting = std::get_if<Properties>(&v.data)) {
                    removeIf(*setting, [](const Property& p) { return p.name.text == "TriangleSorting"; });
                }
            }
        }
    }

    // ------------------------------------------------------------ textures

    void writeTexture(Item& i, Output::Export& e) {
        std::string format = nameOf(i.properties, "Format");
        if (format.empty()) {
            format = "PF_A8R8G8B8";
        }
        const bool isNormalMap = nameOf(i.properties, "CompressionSettings").find("Normalmap") != std::string::npos;
        Reader r = mPackage.reader(*i.object);
        r.seek(i.nativeAt);
        std::vector<Mip> mips = readMips(r);
        const std::deque<Bytes> cached = loadCached(i, mips);    // owns what is not in the package
        Image made;    // owns the picture if it is not one of the game's

        const auto tooBig = [&](const Mip& m) { return m.longest() > mOptions.maxTexture; };
        if (mOptions.maxTexture == NO_PIXELS) {
            mips.clear();
        }
        else if (!mips.empty() && imageSize(format, mips[0].width, mips[0].height)
            && (std::all_of(mips.begin(), mips.end(), tooBig) || (mOptions.maxTexture < BLOCK_SIZE && isBlockFormat(format)))) {
            // The game's own small mips are not smaller than a block
            const Mip& from = sourceFor(mips);
            made = scaleDown(format, from.width, from.height, from.data, mOptions.maxTexture);
            mReport->notes["Textures downscaled by the generator"]++;
        }
        else {
            std::erase_if(mips, tooBig);
        }
        if (made.data.empty() && mips.empty() && mOptions.maxTexture != NO_PIXELS) {
            made = plainImage(isNormalMap, mOptions.maxTexture);
            mReport->notes["Textures without pixel data, replaced with a plain color"]++;
        }
        if (!made.data.empty()) {
            mips = { { made.width, made.height, made.data, 0, 0, 0 } };
            format = made.format;
        }

        for (const char* gone : { "SizeX", "SizeY", "Format", "MipTailBaseIdx", "TextureFileCacheName", "FirstResourceMemMip",
                 "DeferCompression", "bIsSourceArtUncompressed" }) {
            removeIf(i.properties, [&](const Property& p) { return p.name.text == gone; });
        }
        const Properties size = { makeInt("SizeX", mips.empty() ? 0 : mips[0].width), makeInt("SizeY", mips.empty() ? 0 : mips[0].height),
            makeEnum("Format", "EPixelFormat", format.c_str()), makeInt("MipTailBaseIdx", std::max(static_cast<std::int32_t>(mips.size()) - 1, 0)) };
        i.properties.insert(i.properties.begin(), size.begin(), size.end());
        writeProperties(i, e);

        Output::bulk(e, {});    // no source picture
        e.body.put(static_cast<std::int32_t>(mips.size()));
        for (const Mip& m : mips) {
            Output::bulk(e, m.data);
            e.body.putAs<std::int32_t>(m.width, m.height);
        }
        e.body.raw(guid(mPackage.path(*i.object, false)));
        e.body.putAs<std::int32_t>(0, 0, 0);    // nothing for mobile devices and Flash
        Output::bulk(e, {});
        e.body.putAs<std::int32_t>(0);
    }

    // Loads the mips up to the limit from the cache, and leaves out the others that are there
    std::deque<Bytes> loadCached(Item& i, std::vector<Mip>& mips) {
        std::deque<Bytes> loaded;
        const std::string cache = nameOf(i.properties, "TextureFileCacheName");
        const bool onlyCached = std::all_of(mips.begin(), mips.end(), [](const Mip& m) { return m.data.empty(); });
        bool isMissing = false;
        for (Mip& m : mips) {
            const bool isNeeded = m.longest() <= mOptions.maxTexture || (onlyCached && &m == &mips.back());
            if (!m.data.empty() || !isNeeded || mOptions.maxTexture == NO_PIXELS) {
                continue;
            }
            if (mCaches.find(cache).empty()) {
                isMissing = true;
                continue;
            }
            try {
                m.data = loaded.emplace_back(mCaches.read(cache, m.offset, m.storedSize, m.size));
            }
            catch (const PackageError& e) {
                problem(i, e.what());
            }
        }
        if (isMissing) {
            mReport->notes["Textures limited to the version in the package, because the .tfc file with larger ones was not found"]++;
        }
        std::erase_if(mips, [](const Mip& m) { return m.data.empty(); });
        return loaded;
    }

    // The smallest one that is still good enough to scale down
    const Mip& sourceFor(const std::vector<Mip>& mips) const {
        for (std::size_t k = mips.size(); k-- > 0;) {
            if (mips[k].longest() >= 2 * std::max(mOptions.maxTexture, BLOCK_SIZE) || k == 0) {
                return mips[k];
            }
        }
        return mips.front();
    }

    // ------------------------------------------------------------ materials

    // The game's materials have lost all nodes but the parameters. What is left:
    // - all settings, and inputs that lead straight to a parameter
    // - a picture or color, so that materials can be told apart
    // - a node that all parameters lead to, at an input that is not used. Without it, the editor for material instances
    //   would not show them, because it only lists what the material can reach
    void writeMaterial(Item& i, Output::Export& e) {
        const std::vector<Item*>& parameters = mParameters[i.object->index];

        removeIf(i.properties, [&](const Property& p) {
            const std::string& n = p.name.text;
            if (n == "Expressions" || n == "MaterialFunctionInfos" || n == "EditorComments" || n == "EditorCompounds" || qualitySwitch(p)) {
                return true;
            }
            if (p.kind != Kind::Struct || !p.tag.text.ends_with("MaterialInput")) {
                return false;
            }
            const auto* input = std::get_if<Properties>(&p.value.data);
            return !input || !compiles(referenceOf(const_cast<Properties&>(*input), "Expression"));
        });

        std::vector<Value> nodes, inputs;    // references are already those of the output here
        const auto link = [](std::int32_t node) { return Value { Properties { makeReference("Expression", node) } }; };
        for (const Item* p : parameters) {
            nodes.push_back({ Reference { p->reference } });
            inputs.push_back({ Properties { makeStruct("Input", "ExpressionInput", link(p->reference)) } });
        }

        Properties extra;
        const bool unlit = nameOf(i.properties, "LightingModel") == "MLM_Unlit";
        if (const char* shown = unlit ? "EmissiveColor" : "DiffuseColor"; !find(i.properties, shown)) {
            const Picture picture = bestPicture(parameters, materialTextures(i));
            std::int32_t preview = picture.parameter ? picture.parameter->reference : 0;
            if (!preview) {
                Properties node;
                if (picture.texture) {
                    node.push_back(makeReference("Texture", resolve(picture.texture)));
                }
                else {
                    const Bytes seed = guid(mPackage.path(*i.object, false));
                    for (std::size_t c = 0; c < 3; ++c) {
                        Writer w;
                        w.put(0.1f + 0.5f * static_cast<float>(seed[c]) / 255);
                        node.push_back({ c == 0 ? "R" : c == 1 ? "G" : "B", Kind::Float, 0, {}, { std::move(w.bytes) } });
                    }
                }
                node.push_back(makeReference("Material", i.reference));
                place(node, 200, 0);
                preview = addNode(picture.texture ? "MaterialExpressionTextureSample" : "MaterialExpressionConstant3Vector", "DummyPreview",
                    i.reference, node);
                nodes.push_back({ Reference { preview } });
            }
            extra.push_back(makeStruct(shown, "ColorMaterialInput", link(preview)));
        }
        if (!inputs.empty() && !find(i.properties, "SubsurfaceScatteringRadius")) {
            Properties node { makeArray("Inputs", std::move(inputs)), makeReference("Material", i.reference) };
            place(node, 200, 200);
            const std::int32_t list = addNode("MaterialExpressionCustom", "DummyParameters", i.reference, node);
            nodes.push_back({ Reference { list } });
            extra.push_back(makeStruct("SubsurfaceScatteringRadius", "ScalarMaterialInput", link(list)));
        }
        if (!nodes.empty()) {
            extra.push_back(makeArray("Expressions", std::move(nodes)));
        }

        // Two lists, because their references mean different things: the first one ends without the name None
        Writer first;
        mOutput->properties(first, i.properties, [&](std::int32_t r) { return resolve(r); });
        e.body.raw(View(first.bytes).first(first.size() - 8));
        mOutput->properties(e.body, extra, [](std::int32_t r) { return r; });

        e.body.putAs<std::int32_t>(1, 0, 0, 0);    // one quality level. Errors, lengths of dependencies
        e.body.raw(guid(mPackage.path(*i.object, false) + ":shader"));    // UDK has no shaders for this id, so it compiles them
        e.body.zeros(13 * 4);    // textures, what the shaders use, blend mode of instances
    }

    // Whether a node gives a value although everything that led to it is gone
    bool compiles(std::int32_t expression) {
        if (expression <= 0 || !alive(expression)) {
            return false;
        }
        Item& node = mItems[static_cast<std::size_t>(expression) - 1];
        return isA(node, "MaterialExpressionScalarParameter") || isA(node, "MaterialExpressionVectorParameter")
            || (isA(node, "MaterialExpressionTextureSampleParameter2D") && hasPicture(referenceOf(node.properties, "Texture")));
    }

    // Only textures in this package. Others may be missing in UDK
    bool hasPicture(std::int32_t texture) {
        return mOptions.maxTexture != NO_PIXELS && texture > 0 && alive(texture) && isA(mItems[static_cast<std::size_t>(texture) - 1], "Texture2D");
    }

    static void place(Properties& list, int x, int y) {
        removeIf(list,
            [](const Property& p) { return p.name.text == "MaterialExpressionEditorX" || p.name.text == "MaterialExpressionEditorY"; });
        list.push_back(makeInt("MaterialExpressionEditorX", x));
        list.push_back(makeInt("MaterialExpressionEditorY", y));
    }

    std::int32_t addNode(const char* cls, const char* name, std::int32_t material, const Properties& list) {
        const std::int32_t reference = mOutput->reserve();
        Output::Export& e = mOutput->at(reference);
        e.cls = mOutput->importClass("Engine", cls);
        e.outer = material;
        e.name = name;
        e.flags = LOAD_ALWAYS | TRANSACTIONAL;
        e.body.putAs<std::int32_t>(-1);
        mOutput->properties(e.body, list, [](std::int32_t r) { return r; });
        return reference;
    }

    // The textures that the material's shaders use, which includes those of nodes that are gone
    std::vector<std::int32_t> materialTextures(const Item& i) {
        Reader r = mPackage.reader(*i.object);
        r.seek(i.nativeAt);
        std::vector<std::int32_t> out;
        try {
            r.skip(4);
            for (std::int32_t n = r.count(4); n; n--) {
                r.rawText();    // compile errors
            }
            r.skip(8 * std::int64_t(r.count(8)));
            r.skip(4 + 16 + 4);
            for (std::int32_t n = r.count(4); n; n--) {
                const std::int32_t texture = mPackage.reference(r);
                if (const Object* t = mPackage.object(texture); t && t->className.find("Texture") == std::string::npos) {
                    return {};
                }
                out.push_back(texture);
            }
        }
        catch (const PackageError&) {
            return {};
        }    // only a preview: not worth a report
        return out;
    }

    struct Picture {
        std::int32_t texture = 0;
        const Item* parameter = nullptr;
    };    // the parameter that has it, if one does

    // The one that most likely shows what the material looks like
    Picture bestPicture(const std::vector<Item*>& parameters, const std::vector<std::int32_t>& textures) {
        int best = 0;
        Picture out;
        const auto consider = [&](std::int32_t texture, const std::string& parameter, const Item* from) {
            if (!hasPicture(texture)) {
                return;
            }
            Properties& list = mItems[static_cast<std::size_t>(texture) - 1].properties;
            const std::string name = lower(mPackage.object(texture)->name.str()), use = lower(parameter),
                              settings = nameOf(list, "CompressionSettings");
            const auto has = [](const std::string& text, std::initializer_list<const char*> words) {
                return std::any_of(words.begin(), words.end(), [&](const char* w) { return text.find(w) != std::string::npos; });
            };
            if (settings.find("Normalmap") != std::string::npos || settings == "TC_Grayscale"
                || nameOf(list, "LODGroup") == "TEXTUREGROUP_ColorLookupTable" || name.ends_with("_n")
                || has(name, { "normal", "noise", "mask", "_pack", "grad", "curve", "lookup", "cube" })) {
                return;
            }
            if (has(use, { "normal", "mask", "noise", "lookup" })) {
                return;
            }
            const int score = 1 + 2 * has(use, { "diff", "albedo", "color", "base" })
                + 2 * (name.ends_with("_d") || has(name, { "diff", "albedo", "_rgb", "_clr", "color" }));
            if (score > best) {
                best = score;
                out = { texture, from };
            }
        };
        for (Item* p : parameters) {
            if (isA(*p, "MaterialExpressionTextureSampleParameter2D")) {
                consider(referenceOf(p->properties, "Texture"), nameOf(p->properties, "ParameterName"), p);
            }
        }
        for (std::int32_t t : textures) {
            consider(t, "", nullptr);
        }
        return out;
    }

    const Package& mPackage;
    Schema& mSchema;
    const Options& mOptions;
    const KeySet& mElsewhere;
    const PartUses& mUses;
    Report* mReport;
    Split* mSplit;
    TextureCaches mCaches;
    std::set<std::int32_t> mUnavailable;
    std::map<std::pair<std::int32_t, std::size_t>, std::map<std::int32_t, int>> mPlacedMaterials;    // How often each one is in the slot of a mesh
    std::vector<Item> mItems;
    std::map<std::int32_t, std::vector<Item*>> mParameters;    // of each material
    std::set<std::string> mTitles;
    std::map<std::string, std::vector<Item*>> mGroups;    // what this package adds to those of a split, by title in lower case
    Output* mOutput = nullptr;
};

}

bool isAlwaysRemoved(const Package& package, const Object& object) {
    if (!object.size || !object.cls || isScriptClass(object.className)) {
        return true;
    }
    for (const Object* o = &object; o; o = package.object(o->outer)) {
        if (o->index < 0) {
            continue;
        }
        if (o->flags & CLASS_DEFAULT || o->name.text.starts_with("Default__") || o->className.starts_with("SoundNode")
            || std::any_of(std::begin(UNWANTED), std::end(UNWANTED), [&](const auto& u) { return o->className == u.cls; })) {
            return true;
        }
    }
    return false;
}

std::string keyOf(const Package& package, const Object& object) {
    return lower(object.className + " " + fullPath(package, object));
}

bool isGrouped(const Package& package, const Object& object) {
    const Object* group = groupOf(package, object);
    return group && group != &object && object.className != "Package" && !isAlwaysRemoved(package, object);
}

bool isSplitOff(const Package& package, const Object& object) {
    const std::string title = groupTitle(package, object);
    return isGrouped(package, object) && !isUdkPackage(title) && !isOmitted(title);
}

std::string groupTitle(const Package& package, const Object& object) {
    const Object* group = groupOf(package, object);
    return group ? lower(group->name.str()) : "";
}

Bytes convert(const Package& package, Schema& schema, const Options& options, const KeySet& elsewhere, const PartUses& uses,
    Report& report)
{
    return Converter(package, schema, options, elsewhere, uses, &report).run();
}

void split(const std::vector<const Package*>& packages, std::size_t which, Schema& schema, const Options& options, const PartUses& uses,
    const std::function<bool(const std::string&, Bytes, const Report&)>& done) {
    Split all;
    const KeySet none;
    std::deque<Converter> parts;
    for (const Package* p : packages) {
        parts.emplace_back(*p, schema, options, none, uses, nullptr, &all).analyse();
    }
    for (Converter& part : parts) {
        part.enter();
    }
    for (Converter& part : parts) {
        part.prepare();
    }
    for (const std::string& title : parts[which].titles()) {
        if (useOf(uses, title) != PartUse::Generate) {
            continue;
        }
        all.current = title;
        Output output;
        for (Converter& part : parts) {
            part.begin(output);
        }
        for (Converter& part : parts) {
            part.writeCurrent();
        }
        if (!done(all.titles[title], output.finish(parts.front().guidOf(title)), all.reports[title])) {
            return;
        }
    }
}

}
