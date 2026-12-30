#include "PackageCategories.hpp"

#include <QHash>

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

bool isIgnored(const QString& package) {
    // Such as p04e1b65ee30c8b03b566_SF
    static const QRegularExpression pattern("(_T_SF|^p[0-9a-f]{20}_SF)$", QRegularExpression::CaseInsensitiveOption);
    return pattern.match(package).hasMatch();
}

QString folderOf(const QString& package) {
    // The first category counts, so the sounds of a map are with the map
    const quint32 categories = categoriesOf(package);
    int first = 0;
    while (first < packageCategories().size() && !(categories & (1u << first))) {
        ++first;
    }
    const QString category = first < packageCategories().size() ? packageCategories()[first].name : QString();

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
        return QString(category).remove(' ');
    }
    for (const char* prefix : { "GFX", "GameInfo" }) {
        if (package.startsWith(prefix, Qt::CaseInsensitive)) {
            return prefix;
        }
    }
    return "Misc";
}
