# Dummy Assets

A plugin for [RLMM Toolkit](https://github.com/RocketLeagueMapmaking/RLMM-Toolkit) that generates Rocket League Dummy
Assets for UDK: packages containing the game's meshes, materials, textures and particle systems by name, with
placeholders, simplified versions or the complete content.

## Requirements

- The packages to generate Dummy Assets from, decrypted and decompressed, for example with
  [RLUPKTool](https://github.com/RocketLeagueMapmaking/RLMM-Toolkit-RLUPKTool). This plugin contains no decryption.
- The six Core UPKs `AkAudio`, `Core`, `Engine`, `GFxUI`, `ProjectX` and `TAGame`, also decrypted and decompressed.
  Packages do not contain the types of array elements, so the generator reads them from the class declarations in the Core
  UPKs. The plugin finds the Core UPKs in the selected folder, the output folder of RLUPKTool or the folder used by the Dummy
  Classes plugin, in this order.
- `Startup`, in one of the same folders. Without it, references to the assets that it contains are set to None.
- For textures larger than 64 pixels: the `.tfc` files in Rocket League's `TAGame\CookedPCConsole` folder. The plugin finds
  them if the folder is selected in RLUPKTool, if the toolkit knows the location of the game, or if they are next to the
  packages.

## Usage

1. Select the folder containing the packages. By default, it is the output folder of RLUPKTool.
2. Check the packages to generate Dummy Assets from. The buttons above the list filter it by category, and **Check all**
   applies to the displayed packages.
3. Select the output folder and the quality, then click **Generate**.

The generated packages have the names of the original packages without `_decrypted`, because UDK identifies packages by file
name. Existing Dummy Assets are replaced. The game's own packages are never overwritten.

### Folders

The packages are sorted into subfolders of the output folder, with the same categories as the filters: `Cars`, `Boosts`,
`GoalExplosions` and so on. Maps have one folder each, such as `Maps\BeckwithPark`, which also contains their sounds and
preview images. Maps that the plugin does not know have a folder with the first word of their name. Menus are in `GFX`, game
modes in `GameInfo`, and everything else is in `Misc`.

The packages from inside `Startup` and `TAGame` are sorted into the same folders. Assets of several maps are in `Maps\Shared`,
and effects in `Effects`. `Core` only contains the packages that the whole game depends on, such as `PhysicalMaterials`,
`Archetypes` and `Vehicle_Shared`.

UDK finds packages in all subfolders of `Content` by their names, so each package must only exist once. When a package is
generated, an older one directly in the output folder is deleted. If there is one in another subfolder, it is kept, and the
status and the report contain a warning.

### Quality

| Preset | Meshes | Textures |
|---|---|---|
| Name Only | Invisible, but with all material slots | No pixels |
| Bounding Box | A box with the original bounds | One pixel of the average color |
| Simplified | At most 256 vertices | At most 64 pixels per side |
| Full Quality | Complete | Largest version available |
| Custom | **Max vertices** | **Max texture** |

The estimated output size is an upper limit, and is usually too high. For Full Quality, packages can be larger than the
game's, because UDK also stores the source triangles of meshes (372 bytes each) and does not compress textures.

### Generated assets

All assets retain their name, path, class and settings, so that references in a map match the game's assets.

| Asset | Content |
|---|---|
| Meshes | Only the highest level of detail. [meshoptimizer](https://github.com/zeux/meshoptimizer) reduces the vertices, and every material slot keeps at least one triangle. If a mesh has too many materials for the vertex limit, it is replaced with a box. Static meshes never have more than 65,535 vertices, which is what UDK supports. Simple collision is only included without a vertex limit. UDK saves it in maps, where another shape could replace the original one in the game |
| Skeletal meshes | The same qualities, always with the complete skeleton, sockets and list of materials. Vertices keep their bones when a mesh is simplified, and a box follows the root bone. Simulated cloth and collision per polygon are removed |
| Physics assets | Copied |
| Textures | The game's own smaller versions up to the limit. Textures stored only in full size are downscaled. Below 4 pixels, compressed formats are replaced with A8R8G8B8 |
| Materials | All settings and parameters. The game's packages do not contain the other nodes, so the most suitable texture is displayed instead, or a color |
| Material instances | All parameters except static switches |
| Particle systems, archetypes, sound cues and other objects | Copied |

Level contents, lightmaps, animations, morph targets, fonts, prefabs and material functions are removed. References to
removed objects are set to None.

The node `DummyParameters` connects all parameters of a material to an unused input. UDK's material instance editor only
lists connected parameters.

In packages of maps, the game removes the materials of nearly all meshes, because every placed object has its own list. The
empty slots are filled in from these objects. If they differ, such as for both teams, the most frequent material is used.

If a package refers to an object that neither has a file nor is in `Startup` or a Core UPK, the reference is set to None, and the
report contains the number of these references.

### Core

Many packages that the game's assets refer to have no file of their own, such as `PhysicalMaterials`, `PostProcess`,
`FX_Textures` and `FXActorEvents`. The game stores their contents in `Startup` and `TAGame`, and UDK reports that it cannot
find them. Both are listed in the **Core** category. The plugin splits them into up to 310 packages with the original names and
sorts these into the [folders](#folders). Generate them once before opening maps or other Dummy Assets in UDK, and again after
game updates.

- Packages that belong to another category, such as `Explosion_Portal` or `Body_Octane`, are only generated if at least one
  package of that category is checked as well. To add a category later, check `Startup` and `TAGame` together with it. Packages in
  `Effects`, `GFX` and `Misc`, and the sounds of cars and the ball (`SFX_...`), are always generated.
- References to packages that are left out are set to None, unless the output folder already contains the package. In a
  material, UDK's default texture is used instead. Packages from an earlier run are not deleted. `report.txt` lists what was left
  out.
- Some packages are divided between `Startup`, `TAGame` and `ProjectX`. They are always merged, so it does not matter which one
  is generated first.
- Packages that are also part of UDK are skipped, such as `EngineMaterials`, because UDK needs its own version of them.
- The item collections `Pack_...` are skipped because they are empty, and so are `ProductsDB`, `ProductPaint`,
  `ProductSpecialEdition`, `DLCPacks`, `Bots` and `IntroCarTemplates`, which only have names and settings of items. References
  to them are set to None.

Thumbnail packages, which end in `_T_SF`, item collections, which start with `Pack_`, and unreleased items with random names
are not listed.

### Report

`report.txt` in the output folder lists the removed objects of each package with the reason, and everything that could not
be read. Read errors usually indicate that a game update has changed the package format.

## Code

- `core` contains all package functionality. It does not depend on Qt and can be used by other tools:

  ```cmake
  add_subdirectory(core)
  target_link_libraries(MyTool PRIVATE DummyAssetsCore)
  ```

  | File | Purpose |
  |---|---|
  | `Generator` | Generates and saves packages, and writes the report |
  | `Converter` | Determines which objects are kept, and rebuilds them. Splits `Startup` and `TAGame` |
  | `Assets` | Reads meshes, textures and `.tfc` files |
  | `Mesh` | Boxes, simplification, and writing static meshes |
  | `SkeletalMesh` | Writes skeletal meshes |
  | `Estimate` | Estimates the output size without generating |
  | `Image` | Downscales textures: DXT1, DXT3, DXT5, BC5, A8R8G8B8, G8 and V8U8 |
  | `Package` | Package tables: names, imports, exports |
  | `PackageCheck` | Detects encrypted and compressed packages |
  | `Schema` | Class and struct declarations of the Core UPKs |
  | `Properties` | Property values of an object |
  | `Output` | Writes packages in UDK's format |
  | `Bytes` | Binary reading and writing, zlib decompression |

  To support another class with binary data, add it to `rebuilds()` and `writeContent()` in `Converter.cpp`.

- `src/DummyAssetsWidget.cpp`: the tab.
- `src/AssetGeneration.cpp`: generates packages in the background, without widgets.
- `src/PackageFiles.cpp`: finds the game's packages and textures.
- `src/Qualities.cpp`: the quality presets.
- `external/meshoptimizer`: a submodule. Its license is in `LICENSES.txt`, which is part of the release.
- `src/PackageCategories.cpp`: the categories of the filter, which are the same as in RLUPKTool, and the folders of the
  maps.
- `src/DummyAssets.cpp`: the plugin interface loaded by the toolkit.
- `include/PluginManifest.hpp`: the plugin's name, author and other metadata. The version is set by the build from the
  release tag.
- `tests`: runs the generator from the command line, and compares its packages with the originals. `check_output.py` does
  not use the generator's code. The scripts require Python 3.12.

  ```
  cmake -S tests -B build/tests
  cmake --build build/tests --config Release

  generate --vertices 256 --texture 64 <folder with the Core UPKs> <output folder> <packages>...
  python tests/check_output.py <original> <generated> 64 256
  python tests/check_split.py <folder with Startup and the Core UPKs> <folder with the packages from both> 64 256
  ```

`RLMMInterface.hpp` must not be modified. It must match the version in RLMM Toolkit.

## Use from other plugins

Other plugins can generate packages, without including or linking anything. They find this plugin by its ID `DummyAssets` with
the toolkit's `findPlugin`, and its methods and signals by name:

```cpp
connect(dummyAssets, SIGNAL(generationProgress(int, int)), this, SLOT(onProgress(int, int)));
connect(dummyAssets, SIGNAL(generationFinished(int, QStringList, QString, bool)), this, SLOT(onFinished(int, QStringList, QString, bool)));

QString error;
const bool isSupported = QMetaObject::invokeMethod(dummyAssets, "generatePackages", Q_RETURN_ARG(QString, error),
    Q_ARG(QStringList, packages), Q_ARG(QString, corePackagesFolder), Q_ARG(QString, outputFolder), Q_ARG(QString, "Simplified"));
```

| Method | Purpose |
|---|---|
| `QStringList categoryNames()` | The categories of the filter |
| `QStringList qualityNames()` | The quality presets, without Custom |
| `QVariantMap qualityLimits(quality)` | `maxVertices` and `maxTexture` of a preset |
| `QVariantList vertexLimits()`, `QVariantList textureLimits()` | What can be selected for Custom: maps with `name` and `value` |
| `QStringList packagesIn(folder, categories)` | The files in a folder that belong to the categories and can contain assets |
| `QString generatePackages(packages, corePackagesFolder, outputFolder, quality)` | Generates packages |
| `QString generateCustomPackages(packages, corePackagesFolder, outputFolder, maxVertices, maxTexture)` | Generates packages with own limits instead of a preset |
| `void cancelGeneration()` | Cancels it |

The returned text of `generatePackages` and `generateCustomPackages` is empty if it has started. Otherwise, it contains the reason and can be displayed.
`generationFinished` always follows a start. It has the number of packages, the failures with their reasons, the summary that
the tab displays, and whether it was canceled. Only one run is possible at a time, including that of the tab.

## Build

meshoptimizer is a submodule. Download it once after cloning:

```powershell
git submodule update --init
```

With Docker in Windows containers mode, in PowerShell:

```powershell
# Once, or when the Dockerfile changes (downloads several GB)
docker build -t rlmm-plugin-build -m 4g docker

# Every build
docker run --rm -m 4g -v "${PWD}:C:\src" rlmm-plugin-build
```

Copy the DLL from `dist` to a `plugins` folder next to `RLMMToolkit.exe`, and start the toolkit.

Without Docker, you need CMake 4.2, Visual Studio 2026's C++ tools and Qt. Set `CMAKE_PREFIX_PATH`
to your Qt folder, such as `C:\Qt\6.10.2\msvc2022_64`, and run:

```powershell
cmake -B build
cmake --build build --config Release
cmake --install build --config Release --prefix dist
```

Qt refuses to load a plugin that was built with a newer minor version than the toolkit, which uses
6.10. It also refuses a debug plugin in a release toolkit.

## Release

Push a tag such as `1.0.0`. GitHub Actions builds the plugin and attaches a zip to a new release.
In the toolkit, the Plugins tab can then add the plugin by the address of its GitHub repository,
and offers an update whenever there is a release with a higher version.
