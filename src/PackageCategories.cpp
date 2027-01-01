#include "PackageCategories.hpp"

#include <QHash>

#include <bit>

namespace {

PackageCategory category(const QString& name, const QString& icon, const QString& pattern) {
    return { name, icon, QRegularExpression(pattern, QRegularExpression::CaseInsensitiveOption) };
}

// By the first word in the names of their packages
const QHash<QString, QString>& mapFolders() {
    static const QHash<QString, QString> instance = {
        { "arc", "Arc" },
        { "bb", "NFL" },
        { "beach", "SaltyShores" },
        { "bg", "MainMenu" },
        { "chn", "ForbiddenTemple" },
        { "cs", "ChampionField" },
        { "eurostad", "Mannfield" },
        { "eurostadium", "Mannfield" },
        { "farm", "Farmstead" },
        { "ff", "Vida" },
        { "fni", "FireNIce" },
        { "haunted", "UrbanCentralHaunted" },
        { "hoopsstadium", "Hoops" },
        { "hoopsstreet", "HoopsStreet" },
        { "ko", "Knockout" },
        { "labs", "Labs" },
        { "menu", "MainMenu" },
        { "music", "NeonStadium" },
        { "neotokyo", "NeoTokyo" },
        { "outlaw", "Deadeye" },
        { "park", "BeckwithPark" },
        { "shattershot", "Dropshot" },
        { "stadium", "DFHStadium" },
        { "street", "SovereignHeights" },
        { "swoosh", "Nike" },
        { "throwbackhockey", "ThrowbackStadium" },
        { "throwbackstadium", "ThrowbackStadium" },
        { "trainstation", "UrbanCentral" },
        { "tutorial", "Tutorial" },
        { "tutorialadvanced", "Tutorial" },
        { "tutorialbeginner", "Tutorial" },
        { "tutorialtest", "Tutorial" },
        { "uf", "FuturaGardens" },
        { "underwater", "AquaDome" },
        { "utopiastadium", "UtopiaStadium" },
        { "wasteland", "Wasteland" },
        { "woods", "DriftWoods" },
    };
    return instance;
}

struct PartFolder {
    QString name;
    QRegularExpression pattern;
};

// The first match counts. Checked with the contents of the packages and what refers to them, as of December 2026
const QList<PartFolder>& partFolders() {
    const auto folder = [](const QString& name, const QString& pattern) {
        return PartFolder{ name, QRegularExpression("^(" + pattern + ")$", QRegularExpression::CaseInsensitiveOption) };
    };
    static const QList<PartFolder> instance = {
        // Settings, lists and materials that everything else depends on
        folder("Core", "Archetypes|CameraShakes|CarColors|CertifiedStat|CrowdActor|CustomColors|ESportsTeamDatabase|HandlingPresets"
            "|Explosion_Assets|LightCurveTypes|MapList|PhysicalMaterials|PostProcess|ProductSlots|StatEvents"
            "|ThumbnailRenderer(s|_Assets)|Trophy_Textures|Vehicle_(Parent_Materials|Parent_Textures|Shared)|XPManager"),
        folder("Maps/Arc", "SpaceStation_.*"),
        folder("Maps/ChampionField", "CS_.*|Stadium_ChampField_.*"),
        folder("Maps/Deadeye", "Outlaw_.*"),
        folder("Maps/Labs", "Labs.*"),
        folder("Maps/Mannfield", "Mannfield.*"),
        // Used by several maps, or it is not known by which
        folder("Maps/Shared", "City(_.*)?|FieldSkin_.*|FutureStadium_.*|FutureTech(_.*)?|Grass(_.*)?|Phill_Stadium|Pong_.*|Proto_.*"
            "|Side_BPW(_.*)?|Stadiums?_.*|Tyler_Test"),
        folder("GFX", "GFX_.*|UI_.*"),
        folder("Audio", "SFX_.*"),
        folder("Effects", "FX.*|.*_FX|.*Effects|EffectsMaps|ViralFX|Buff_.*|Supersonic_.*|LensFlares(_.*)?|General_Parents|Portal_Parent"
            "|ItemsMode|Knockout"),
        folder("Cars", "Chassis_.*|Vehicle_.*|Engine_Incinerator(_.*)?"),
        folder("Wheels", "Rim_.*|Tire_.*"),
        folder("Boosts", "Parent_Boost_.*"),
        folder("PaintFinishes", "Detail_.*"),
    };
    return instance;
}

// The first category of the package, or an empty string
QString categoryOf(const QString& package) {
    const quint32 categories = categoriesOf(package);
    return categories ? packageCategories()[std::countr_zero(categories)].name : QString();
}

QString folderOfCategory(const QString& category) {
    return QString(category).remove(' ');
}

}

// Checked with the names of all packages and the slots of all items, as of December 2026. A few
// packs have items of several kinds, and are listed by what is in them. The same as in RLUPKTool.
const QList<PackageCategory>& packageCategories() {
    static const QString core = "(Core|Engine|GFxUI|IpDrv|WinDrv|AkAudio|ProjectX|TAGame|Startup|GuidCache|OnlineSubsystem.*)$";
    static const QList<PackageCategory> instance = {
        category("Core", "hardware/cpu", "^" + core),
        // Everything but levels and Core ends in _SF, so this also finds new maps
        category("Maps", "navigation/map", "^(?!" + core + ")(?!.*_SF$)"),
        category("Cars", "misc/meter-high", "^Body_(?!.*Skin)"),
        category("Toppers", "misc/education", "^(Hat_|Crown_|Pack_.*(Hats|Helmets))"),
        category("Antennas", "navigation/flag", "^(Antenna_|AT_|Pennant_|(Country|Streamer|Tourney)?Flag_|Pack_(.*Flags|BB_SF|BB_T_SF|NBA))"),
        category("Wheels", "hardware/disk", "^Wheel"),
        category("Boosts", "media/seek-forward", "^(Boost|S11_SR)"),
        category("Trails", "misc/stars", "^SS_"),
        category("Goal Explosions", "misc/sun", "^(Explosion_|Pack_.*Explosions)"),
        category("Decals", "misc/paint-brush-thin", "^(Skins?_|Body_.*Skin|Pack_.*(Skin|Decals|RLCS|SphereGulp))"),
        category("Borders", "shape/borders", "^AvatarBorder_"),
        category("Banners", "misc/id-card", "^(PlayerBanner_|Pack_.*Banner)"),
        // Includes the sounds of maps and the player anthems
        category("Audio", "audio/speaker-2", "^(AkAudio$|GFxSounds_|Anthem_|Album_|MX_)|_SFX$|_Audio(_Map)?$"),
        category("Engine Sounds", "misc/wave", "^EngineAudio_"),
        category("Paint Finishes", "misc/paint-bucket-drop", "^PaintFinish_"),
    };
    return instance;
}

quint32 categoriesOf(const QString& package) {
    quint32 bits = 0;
    for (int i = 0; i < packageCategories().size(); ++i) {
        if (packageCategories()[i].pattern.match(package).hasMatch()) {
            bits |= 1u << i;
        }
    }
    return bits;
}

quint32 selectedCategories(const QStringList& packages) {
    quint32 selected = 0;
    QList<quint32> undecided;
    for (const QString& package : packages) {
        const quint32 categories = categoriesOf(package);
        if (std::has_single_bit(categories)) {
            selected |= categories;
        }
        else {
            undecided.append(categories);
        }
    }
    for (const quint32 categories : std::as_const(undecided)) {
        if (!(categories & selected)) {
            selected |= categories & (~categories + 1);    // The first one
        }
    }
    return selected;
}

bool isIgnored(const QString& package) {
    // Such as p04e1b65ee30c8b03b566_SF. The items of a pack have their own packages
    static const QRegularExpression pattern("(_T_SF|^Pack_.*_SF|^p[0-9a-f]{20}_SF)$", QRegularExpression::CaseInsensitiveOption);
    return pattern.match(package).hasMatch();
}

QString folderOf(const QString& package) {
    // The first category counts, so the sounds of a map are with the map
    const QString category = categoryOf(package);

    // The preview images of maps are in no category. All packages of a map start with the same word
    if (category == "Maps" || package.endsWith("_MapImage_SF", Qt::CaseInsensitive)) {
        const QString word = package.section('_', 0, 0);
        if (const QString folder = mapFolders().value(word.toLower()); !folder.isEmpty()) {
            return "Maps/" + folder;
        }
        if (word != package) {
            return "Maps/" + word.left(1).toUpper() + word.mid(1);    // A new map
        }
        return "Misc";
    }
    if (!category.isEmpty()) {
        return folderOfCategory(category);
    }
    for (const char* prefix : { "GFX", "GameInfo" }) {
        if (package.startsWith(prefix, Qt::CaseInsensitive)) {
            return prefix;
        }
    }
    return "Misc";
}

QString folderOfPart(const QString& package) {
    for (const PartFolder& folder : partFolders()) {
        if (folder.pattern.match(package).hasMatch()) {
            return folder.name;
        }
    }
    // Items have the same names as in files, except for the ending. Without it, they would be taken for maps
    const QString category = categoryOf(package + "_SF");
    return category.isEmpty() ? "Misc" : folderOfCategory(category);
}

bool isPartIncluded(const QString& package, quint32 categories) {
    const QString folder = folderOfPart(package).section('/', 0, 0);
    // The sounds of SFX_ packages are those of cars and the ball in general
    if (folder == "Core" || package.startsWith("SFX_", Qt::CaseInsensitive)) {
        return true;
    }
    for (int i = 0; i < packageCategories().size(); ++i) {
        if (folderOfCategory(packageCategories()[i].name) == folder) {
            return categories & (1u << i);
        }
    }
    return true;
}
