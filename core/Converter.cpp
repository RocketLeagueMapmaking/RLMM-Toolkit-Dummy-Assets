#include "Converter.hpp"

#include <algorithm>
#include <cmath>
#include <optional>

#include "Image.hpp"
#include "BoxMesh.hpp"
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
    { "ObjectReferencer", "Loader objects" },
    { "ObjectRedirector", "Loader objects" },
    { "Prefab", "Unsupported classes" },
    { "SkeletalMesh", "Unsupported classes" },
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

struct Bulk {
    std::uint32_t flags;
    std::int32_t size;
    View data;
};    // no data if it is in another file or compressed

// The header of bulk data. UDK has the file offset in it, Rocket League only if the data is in another file
struct BulkLayout {
    int offsetInline, offsetSeparate;
};
constexpr BulkLayout BULK_LAYOUTS[] = { { 0, 8 }, { 4, 4 }, { 8, 8 } };

Bulk readBulk(Reader& r, const BulkLayout& layout) {
    constexpr std::uint32_t SEPARATE = 1, COMPRESSED = 0x2 | 0x10 | 0x80;
    Bulk b { r.u32(), 0, {} };
    r.skip(4);
    b.size = r.i32();
    const bool separate = b.flags & SEPARATE;
    const int offset = separate ? layout.offsetSeparate : layout.offsetInline;
    if (!separate && offset) {
        const std::int64_t at = offset == 8 ? r.get<std::int64_t>() : r.i32();
        if (at != static_cast<std::int64_t>(r.pos())) {
            throw PackageError("invalid bulk data offset");
        }
    }
    else {
        r.skip(offset);
    }
    if (separate) {
        return b;
    }
    const View data = r.take(b.size);
    if (!(b.flags & COMPRESSED)) {
        b.data = data;
    }
    return b;
}

// Tries each layout, and takes the first in which everything fits
template <class Read>
auto withLayouts(const Reader& start, Read read) {
    std::string firstError;
    for (const BulkLayout& layout : BULK_LAYOUTS) {
        Reader r = start;
        try {
            return read(r, layout);
        }
        catch (const PackageError& e) {
            if (firstError.empty()) {
                firstError = e.what();
            }
        }
    }
    throw PackageError(firstError);
}

class Converter {
public:
    Converter(const Package& p, Schema& s, const Options& o, Report& r) :
        mPackage(p),
        mSchema(s),
        mOptions(o),
        mReport(r),
        mItems(p.exports.size()) {}

    Bytes run() {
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
        for (Item& i : mItems) {
            if (i.kept) {
                i.reference = mOutput.reserve();
            }
        }
        if (!mOutput.exportCount()) {
            return {};
        }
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
        for (Item& i : mItems) {
            if (i.kept) {
                write(i);
            }
        }
        return mOutput.finish(mPackage.guid);
    }

private:
    struct Item {
        const Object* object = nullptr;
        const Struct* cls = nullptr;
        bool kept = false;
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
        const Object* cls = mPackage.object(o.cls);
        if (!o.size) {
            return drop(i, "Empty objects");
        }
        if (!cls || kindOf(o.className) != Kind::Unknown || o.className == "Function" || o.className == "ScriptStruct"
            || o.className == "Enum" || o.className == "Const" || o.className == "State" || o.className == "TextBuffer"
            || o.className == "MetaData") {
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
        if (const Object* outer = mPackage.object(o.outer); outer && outer->index > 0 && outer->className == "StaticMesh") {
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
        if (!i.kept) {
            mReport.dropped[i.reason][i.object->className]++;
        }
    }

    void problem(const Item& i, const std::string& what) {
        mReport.problems.push_back(i.object->className + " " + mPackage.path(*i.object, false) + ": " + what);
    }

    // Everything that has to be known before the first object is written, because references go in all directions
    void read(Item& i) {
        if (i.object->className == "Package") {
            return;
        }
        try {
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
            PropertyReader reader(mPackage, mSchema, [&](const std::string& what) { problem(i, what); });
            i.properties = reader.read(r, i.cls);
            i.nativeAt = r.pos();
            if (r.left() && !rebuilds(i)) {
                drop(i, "Unsupported binary data");
            }
        }
        catch (const PackageError& e) {
            problem(i, e.what());
            drop(i, "Unreadable objects");
        }
    }

    // Classes whose data after the properties is written anew. For all others there must be none
    bool rebuilds(const Item& i) {
        for (const char* c : { "StaticMesh", "Texture2D", "TextureCube", "TextureRenderTarget2D", "TextureRenderTargetCube", "Material",
                 "MaterialInstance", "StaticMeshComponent", "RB_BodySetup", "AkBank" }) {
            if (isA(i, c)) {
                return true;
            }
        }
        return false;
    }

    // ------------------------------------------------------------ references

    std::int32_t resolve(std::int32_t reference) {
        if (reference > 0) {
            return mItems[static_cast<std::size_t>(reference) - 1].reference;
        }
        if (!reference) {
            return 0;
        }
        const Object& o = *mPackage.object(reference);
        const Object* outer = mPackage.object(o.outer);
        const std::int32_t up = resolve(o.outer);
        if (outer && !up) {
            return 0;    // inside of something that's left out
        }
        return mOutput.importObject(o.classPackage, o.className, up, o.name);
    }

    bool alive(std::int32_t reference) const {
        return reference < 0 || (reference > 0 && mItems[static_cast<std::size_t>(reference) - 1].kept);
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
        Output::Export& e = mOutput.at(i.reference);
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

        if (i.component) {
            e.body.put(resolve(i.templateOwner));
        }
        e.body.putAs<std::int32_t>(-1);    // net index
        if (group) {
            mOutput.name(e.body, {});
        }
        else {
            writeContent(i, e);
        }

        Report::Count& count = mReport.kept[o.className];
        count.objects++;
        count.bytesBefore += o.size;
        count.bytesAfter += e.body.size();
    }

    void writeContent(Item& i, Output::Export& e) {
        clean(i);
        if (isA(i, "StaticMesh")) {
            return writeMesh(i, e);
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
        }
    }

    void writeProperties(const Item& i, Output::Export& e) {
        mOutput.properties(e.body, i.properties, [&](std::int32_t r) { return resolve(r); });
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
        removeIf(i.properties, [](const Property& p) {
            const std::string& n = p.name.text;
            return n == "BodySetup" || n.starts_with("UseSimple") || n == "LODInfo" || n == "LightMapCoordinateIndex";
        });
        i.properties.push_back(makeInt("LightMapCoordinateIndex", 1));
        writeProperties(i, e);

        Reader r = mPackage.reader(*i.object);
        r.seek(i.nativeAt);
        const auto bounds = r.get<Bounds>();
        std::vector<std::int32_t> materials;
        try {
            materials = withLayouts(r, [&](Reader& at, const BulkLayout& layout) { return meshMaterials(at, layout); });
        }
        catch (const PackageError& error) {
            problem(i, std::string("materials could not be read, one empty slot used instead: ") + error.what());
        }
        if (materials.empty()) {
            materials.push_back(0);
        }
        writeBoxMesh(e, bounds, materials, guid(mPackage.path(*i.object, false)));
    }

    std::vector<std::int32_t> meshMaterials(Reader& r, const BulkLayout& layout) {
        r.skip(4 + 24);    // simple collision, the box of the collision tree
        for (int k = 0; k < 2; ++k) {
            const std::int64_t size = r.i32();
            r.skip(size * r.i32());
        }    // its nodes and triangles
        r.skip(5 * 4);
        if (!r.count()) {
            return {};    // levels of detail
        }
        readBulk(r, layout);
        std::vector<std::int32_t> out;
        const std::int32_t sections = r.count(41);
        if (sections > 255) {
            throw PackageError("too many sections");
        }
        for (std::int32_t s = 0; s < sections; ++s) {
            const std::int32_t material = mPackage.reference(r);
            if (const Object* m = mPackage.object(material);
                m && !m->className.starts_with("Material") && m->className != "DecalMaterial") {
                throw PackageError("invalid material reference");
            }
            r.skip(8 * 4);
            r.skip(8 * std::int64_t(r.count(8)));
            r.skip(1);
            out.push_back(resolve(material));
        }
        r.skip(8);    // the positions of the vertices come next
        if (sections && r.i32() != 12) {
            throw PackageError("unexpected data after the sections");
        }
        return out;
    }

    // ------------------------------------------------------------ textures

    struct Mip {
        int width, height;
        View data;
    };

    std::vector<Mip> readMips(const Item& i) {
        Reader r = mPackage.reader(*i.object);
        r.seek(i.nativeAt);
        return withLayouts(r, [](Reader& at, const BulkLayout& layout) {
            readBulk(at, layout);    // the source picture
            std::vector<Mip> out;
            const std::int32_t n = at.count(20);
            if (n > 16) {
                throw PackageError("too many mips");
            }
            for (std::int32_t k = 0; k < n; ++k) {
                const Bulk b = readBulk(at, layout);
                const std::int32_t width = at.i32(), height = at.i32();
                if (width < 1 || height < 1 || width > 16384 || height > 16384) {
                    throw PackageError("invalid mip size");
                }
                if (!b.data.empty()) {
                    out.push_back({ width, height, b.data });
                }
            }
            at.skip(16);    // the cache's id has to fit as well
            return out;
        });
    }

    void writeTexture(Item& i, Output::Export& e) {
        std::string format = nameOf(i.properties, "Format");
        if (format.empty()) {
            format = "PF_A8R8G8B8";
        }
        const std::string compression = nameOf(i.properties, "CompressionSettings");
        std::vector<Mip> mips = readMips(i);
        Image made;    // owns the picture if it is not one of the game's
        const auto tooBig = [&](const Mip& m) { return std::max(m.width, m.height) > mOptions.maxTexture; };
        if (!mips.empty() && std::all_of(mips.begin(), mips.end(), tooBig) && imageSize(format, mips.back().width, mips.back().height)) {
            made = scaleDown(format, mips.back().width, mips.back().height, mips.back().data, mOptions.maxTexture);
            mReport.notes["Textures downscaled by the generator"]++;
        }
        else {
            std::erase_if(mips, tooBig);
        }
        if (made.data.empty() && mips.empty()) {
            made = plainImage(compression.find("Normalmap") != std::string::npos);
            mReport.notes["Textures without pixel data, replaced with a plain color"]++;
        }
        if (!made.data.empty()) {
            mips = { { made.width, made.height, made.data } };
            format = made.format;
        }

        for (const char* gone : { "SizeX", "SizeY", "Format", "MipTailBaseIdx", "TextureFileCacheName", "FirstResourceMemMip",
                 "DeferCompression", "bIsSourceArtUncompressed" }) {
            removeIf(i.properties, [&](const Property& p) { return p.name.text == gone; });
        }
        const Properties size = { makeInt("SizeX", mips[0].width), makeInt("SizeY", mips[0].height),
            makeEnum("Format", "EPixelFormat", format.c_str()), makeInt("MipTailBaseIdx", static_cast<std::int32_t>(mips.size()) - 1) };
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
        mOutput.properties(first, i.properties, [&](std::int32_t r) { return resolve(r); });
        e.body.raw(View(first.bytes).first(first.size() - 8));
        mOutput.properties(e.body, extra, [](std::int32_t r) { return r; });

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
        return texture > 0 && alive(texture) && isA(mItems[static_cast<std::size_t>(texture) - 1], "Texture2D");
    }

    static void place(Properties& list, int x, int y) {
        removeIf(list,
            [](const Property& p) { return p.name.text == "MaterialExpressionEditorX" || p.name.text == "MaterialExpressionEditorY"; });
        list.push_back(makeInt("MaterialExpressionEditorX", x));
        list.push_back(makeInt("MaterialExpressionEditorY", y));
    }

    std::int32_t addNode(const char* cls, const char* name, std::int32_t material, const Properties& list) {
        const std::int32_t reference = mOutput.reserve();
        Output::Export& e = mOutput.at(reference);
        e.cls = mOutput.importClass("Engine", cls);
        e.outer = material;
        e.name = name;
        e.flags = LOAD_ALWAYS | TRANSACTIONAL;
        e.body.putAs<std::int32_t>(-1);
        mOutput.properties(e.body, list, [](std::int32_t r) { return r; });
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
    Report& mReport;
    std::vector<Item> mItems;
    std::map<std::int32_t, std::vector<Item*>> mParameters;    // of each material
    Output mOutput;
};

}

Bytes convert(const Package& package, Schema& schema, const Options& options, Report& report) {
    return Converter(package, schema, options, report).run();
}

}
