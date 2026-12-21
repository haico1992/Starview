// ============================================================================
// platform_shims_test.cpp — Phase 1 headless verification
// ----------------------------------------------------------------------------
// Exercises: XDG paths, INI read/write/delete round-trip (Win32 semantics),
// single-instance IPC round-trip, trash (recoverable), natural sort.
// Exit code 0 on success, 1 on failure.
// ============================================================================
#include "sv_file_ops.h"
#include "sv_ini.h"
#include "sv_mime.h"
#include "sv_single_instance.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>

namespace fs = std::filesystem;

static int g_failures = 0;

#define CHECK(cond, what)                                                      \
    do {                                                                       \
        if (cond) {                                                            \
            std::printf("ok   %s\n", what);                                     \
        } else {                                                               \
            std::printf("FAIL %s\n", what);                                     \
            ++g_failures;                                                      \
        }                                                                      \
    } while (0)

int main() {
    // Sandbox XDG dirs so the test never touches the real config.
    fs::path sandbox = fs::temp_directory_path() / ("sv-shims-" + std::to_string(::getpid()));
    fs::remove_all(sandbox);
    fs::create_directories(sandbox);
    setenv("XDG_CONFIG_HOME", (sandbox / "config").c_str(), 1);
    setenv("XDG_DATA_HOME", (sandbox / "data").c_str(), 1);
    setenv("XDG_CACHE_HOME", (sandbox / "cache").c_str(), 1);

    // --- XDG paths ---------------------------------------------------------
    CHECK(svini::ConfigDir() == sandbox.string() + "/config/Starview", "ConfigDir honors XDG_CONFIG_HOME");
    CHECK(svini::IniPath().find("Starview.ini") != std::string::npos, "IniPath resolves to ini file");

    // --- INI round-trip ----------------------------------------------------
    CHECK(svini::Write(L"View", L"Zoom", L"150", L"test.ini"), "Write creates file");
    std::wstring v;
    svini::GetString(L"View", L"Zoom", L"100", v, L"test.ini");
    CHECK(v == L"150", "Read back written value");
    svini::GetString(L"view", L"ZOOM", L"100", v, L"test.ini");
    CHECK(v == L"150", "Section/key matching is case-insensitive");
    svini::GetString(L"View", L"Missing", L"42", v, L"test.ini");
    CHECK(v == L"42", "Missing key returns default");
    CHECK(svini::GetInt(L"View", L"Zoom", 0, L"test.ini") == 150, "GetInt parses value");

    CHECK(svini::Write(L"View", L"Zoom", L"200", L"test.ini"), "Overwrite existing key");
    svini::GetString(L"View", L"Zoom", L"", v, L"test.ini");
    CHECK(v == L"200", "Overwrite replaces value");
    CHECK(svini::Write(L"View", L"NewKey", L"abc", L"test.ini"), "Insert into existing section");
    svini::GetString(L"View", L"NewKey", L"", v, L"test.ini");
    CHECK(v == L"abc", "Inserted key reads back");
    CHECK(svini::DeleteKey(L"View", L"NewKey", L"test.ini"), "DeleteKey removes key");
    svini::GetString(L"View", L"NewKey", L"gone", v, L"test.ini");
    CHECK(v == L"gone", "Deleted key falls back to default");

    // Comments / blank lines / quoted values survive a rewrite.
    {
        std::ofstream f(svini::ConfigDir() + "/raw.ini");
        f << "; leading comment\r\n[Sec]\r\n  Key  =  \"quoted value\"  \r\n# hash comment\r\nOther=1\r\n";
    }
    svini::GetString(L"Sec", L"Key", L"", v, L"raw.ini");
    CHECK(v == L"quoted value", "Quoted value is unquoted and trimmed");
    CHECK(svini::Write(L"Sec", L"Key", L"new", L"raw.ini"), "Rewrite preserves file");
    std::ifstream rf(svini::ConfigDir() + "/raw.ini");
    std::string all((std::istreambuf_iterator<char>(rf)), std::istreambuf_iterator<char>());
    CHECK(all.find("; leading comment") != std::string::npos &&
              all.find("# hash comment") != std::string::npos &&
              all.find("Other=1") != std::string::npos,
          "Comments and sibling keys survive rewrite");

    // --- Single-instance IPC ----------------------------------------------
    const std::string name = "test-" + std::to_string(::getpid());
    svsi::SingleInstance primary;
    CHECK(primary.Listen(name), "Primary instance binds socket");
    svsi::SingleInstance secondary;
    CHECK(!secondary.Listen(name), "Second instance cannot bind (detected as secondary)");
    CHECK(svsi::SingleInstance::Send(name, "/tmp/photo.jpg"), "Payload delivered to primary");
    std::string payload;
    CHECK(primary.Poll(payload) && payload == "/tmp/photo.jpg", "Primary receives payload");
    CHECK(!primary.Poll(payload), "Poll is non-blocking when queue empty");
    CHECK(!svsi::SingleInstance::Send(name + "-nobody", "x"), "Send fails when no instance runs");

    // --- Trash ------------------------------------------------------------
    fs::path victim = sandbox / "victim.txt";
    { std::ofstream f(victim); f << "hello"; }
    std::wstring err;
    CHECK(svfileops::MoveToTrash(victim.wstring(), &err), "MoveToTrash succeeds");
    CHECK(!fs::exists(victim), "File removed from original location");
    const fs::path trashFiles = fs::path(sandbox.string() + "/data/Trash");
    bool foundInTrash = false, foundInfo = false;
    for (const auto& e : fs::directory_iterator(trashFiles / "files"))
        if (e.path().filename() == "victim.txt") foundInTrash = true;
    for (const auto& e : fs::directory_iterator(trashFiles / "info")) {
        if (e.path().filename() == "victim.txt.trashinfo") {
            foundInfo = true;
            std::ifstream f(e.path());
            std::string all((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            if (all.find("[Trash Info]") != std::string::npos &&
                all.find("Path=") != std::string::npos &&
                all.find("DeletionDate=") != std::string::npos)
                std::printf("ok   trashinfo has Path + DeletionDate\n");
            else { std::printf("FAIL trashinfo contents\n"); ++g_failures; }
        }
    }
    CHECK(foundInTrash, "File moved into Trash/files");
    CHECK(foundInfo, "Trash info metadata written");

    // --- Natural sort -----------------------------------------------------
    CHECK(svfileops::NaturalCompare(L"file2.png", L"file10.png") < 0, "natural: file2 < file10");
    CHECK(svfileops::NaturalCompare(L"file10.png", L"file2.png") > 0, "natural: file10 > file2");
    CHECK(svfileops::NaturalCompare(L"IMG_007.jpg", L"IMG_7.jpg") == 0, "natural: leading zeros equal");
    CHECK(svfileops::NaturalCompare(L"a.png", L"a.png") == 0, "natural: equal strings");
    CHECK(svfileops::NaturalCompare(L"b.png", L"a.png") > 0, "natural: b > a");

    // --- default-viewer MIME associations ---------------------------------
    {
        // Isolate from the host's installed starview.desktop: search only
        // this sandbox's data dirs (freedesktop spec: XDG_DATA_DIRS).
        setenv("XDG_DATA_DIRS", (sandbox / "data").c_str(), 1);
        // No .desktop anywhere yet -> not installed, refuses to touch anything.
        svmime::SetDesktopIdOverride("");
        CHECK(!svmime::DesktopFileInstalled(), "mime: no desktop file -> not installed");
        std::string err;
        CHECK(svmime::SetAsDefaultViewer(&err) == -1 && !err.empty(),
              "mime: refuses when desktop file missing");

        // Install a fake .desktop under XDG_DATA_HOME and re-check.
        fs::create_directories(sandbox / "data" / "applications");
        { std::ofstream f(sandbox / "data" / "applications" / "starview.desktop"); f << "[Desktop Entry]\n"; }
        CHECK(svmime::DesktopFileInstalled(), "mime: desktop file detected");

        // Seed a mimeapps.list with unrelated defaults and a foreign image/jpeg
        // default; existing keys must be preserved (with starview prepended).
        fs::create_directories(sandbox / "config");
        {
            std::ofstream f(sandbox / "config" / "mimeapps.list");
            f << "[Default Applications]\n"
                 "image/jpeg=other.desktop;\n"
                 "text/html=thunar.desktop\n"
                 "[Removed Associations]\n"
                 "image/x-foo=gone.desktop\n";
        }
        const int n = svmime::SetAsDefaultViewer(&err);
        CHECK(n > 0, "mime: writes associations");

        std::ifstream in(sandbox / "config" / "mimeapps.list");
        std::string all((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        CHECK(all.find("image/jpeg=starview.desktop;other.desktop;") != std::string::npos,
              "mime: starview prepended, foreign default kept");
        CHECK(all.find("text/html=thunar.desktop") != std::string::npos,
              "mime: unrelated default preserved");
        CHECK(all.find("image/x-nikon-nef=starview.desktop") != std::string::npos,
              "mime: RAW type added (NEF)");
        CHECK(all.find("image/png=starview.desktop") != std::string::npos,
              "mime: missing image types added (PNG)");
        CHECK(all.find("[Removed Associations]") != std::string::npos &&
                  all.find("image/x-foo=gone.desktop") != std::string::npos,
              "mime: other sections preserved");
        CHECK(svmime::AssociationsApplied(), "mime: marked as applied in ini");
        CHECK(svmime::AssociationsApplied(), "mime: first-run marker persisted");

        // Idempotent: a second run must not duplicate starview entries.
        CHECK(svmime::SetAsDefaultViewer(&err) == n, "mime: second run ok");
        std::ifstream in2(sandbox / "config" / "mimeapps.list");
        std::string all2((std::istreambuf_iterator<char>(in2)), std::istreambuf_iterator<char>());
        const size_t pos = all2.find("image/png=");
        CHECK(pos != std::string::npos && all2.find("image/png=starview.desktop;", pos) == pos,
              "mime: png entry stays single");
        // The jpeg handler list must not contain starview twice.
        const size_t jp = all2.find("image/jpeg=");
        const std::string jv = all2.substr(jp, all2.find('\n', jp) - jp);
        CHECK(jv.find("starview.desktop") != std::string::npos &&
                  jv.find("starview.desktop", jv.find("starview.desktop") + 1) == std::string::npos,
              "mime: no duplicate starview in handler list");
    }

    fs::remove_all(sandbox);
    std::printf(g_failures == 0 ? "\nALL PASS\n" : "\n%d FAILURES\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
