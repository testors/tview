#include "Fixtures.h"
#include "Test.h"
#include "core/Album.h"
#include "core/Errors.h"
#include "core/FileOps.h"
#include "core/Housekeeping.h"
#include "core/Shortcuts.h"
#include "core/Store.h"
#include "core/Text.h"

#include <wx/filename.h>
#include <wx/ffile.h>
#include <algorithm>
#include <limits>
#include <set>

using namespace Fixtures;

namespace {
std::vector<wxString> names(const AlbumPtr &album) {
    std::vector<wxString> out;
    for (const Page &p : album->pages) out.push_back(p.name);
    return out;
}
std::vector<wxString> list(std::initializer_list<const char *> items) {
    std::vector<wxString> out;
    for (const char *item : items) out.push_back(wxString::FromUTF8(item));
    return out;
}
wxString path(const wxString &folder, const wxString &name) { return Text::joinPath(folder, name); }
bool exists(const wxString &file) { return wxFileName::FileExists(file); }
wxString fileName(const wxString &file) { return Text::lastComponent(file); }
void touch(const wxString &file, const char *text = "") {
    wxFFile f(file, "wb");
    f.Write(text, strlen(text));
}
void mkdir(const wxString &folder) { wxFileName::Mkdir(folder, wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL); }
void age(const wxString &file, const wxDateTime &when) { wxFileName(file).SetTimes(&when, &when, nullptr); }
} // namespace

TEST(Core, selectedFileAndNumericOrder) {
    const wxString dir = Test::tempDir();
    for (const char *name : {"10.png", "2.png", "1.png", ".hidden.png"}) writeImage(dir, name, 4, 4);
    touch(path(dir, "notes.txt"));
    const AlbumPtr album = Album::open({path(dir, "2.png")});
    CHECK(names(album) == list({"1.png", "2.png", "10.png"}));
    CHECK_EQ(album->start, 1);
    CHECK(album->isListing);
    CHECK(!album->isArchive);
    // A hidden image opened explicitly stays listed.
    const auto hidden = names(Album::open({path(dir, ".hidden.png")}));
    CHECK(std::find(hidden.begin(), hidden.end(), ".hidden.png") != hidden.end());
    // An explicit selection is not a folder listing.
    const AlbumPtr picked = Album::open({path(dir, "10.png"), path(dir, "1.png")});
    CHECK(names(picked) == list({"1.png", "10.png"}));
    CHECK(!picked->isListing);
}

TEST(Core, naturalOrderAndNames) {
    CHECK(Text::naturalCompare("page 2", "page 10") < 0);
    CHECK(Text::naturalCompare("A1", "a1") != 0);
    CHECK(Text::naturalCompare("x", "x") == 0);
    CHECK(Text::naturalCompare("vol 9.zip", "vol 10") < 0);
#ifdef __WINDOWS__
    CHECK_EQ(Text::sanitizeFileName("a/b:c"), wxString("a_b_c"));
    CHECK_EQ(Text::sanitizeFileName("con.png"), wxString("_con.png"));
#else
    CHECK_EQ(Text::sanitizeFileName("a/b:c"), wxString("a_b:c"));
#endif
    // CP949 bytes for "가.png" are not UTF-8.
    const std::string raw("\xb0\xa1.png");
    CHECK_EQ(Text::decodeLegacyName(raw), K("가.png"));
    CHECK_EQ(Text::decodeLegacyName("plain.png"), wxString("plain.png"));
    // Decomposed Hangul (as from macOS zip tools) composes.
    CHECK_EQ(Text::composed(wxString::FromUTF8("\xe1\x84\x92\xe1\x85\xa1\xe1\x86\xab")), K("한"));
}

TEST(Core, unreadableInput) {
    const wxString dir = Test::tempDir();
    CHECK_THROWS(Album::open({dir}));
    touch(path(dir, "a.txt"));
    CHECK_THROWS(Album::open({path(dir, "a.txt")}));
    mkdir(path(dir, "sub"));
    writeImage(dir, "x.png", 2, 2);
    CHECK_THROWS(Album::open({path(dir, "x.png"), path(dir, "sub")}));
    touch(path(dir, "broken.zip"), "not a zip");
    CHECK_THROWS(Album::open({path(dir, "broken.zip")}));
}

TEST(Core, archiveEntriesAndMetadataSkipped) {
    const wxString dir = Test::tempDir();
    const Data a = png(3, 5, *wxRED), b = png(5, 3, *wxBLUE);
    const Data junk = {'j', 'u', 'n', 'k'};
    const wxString book = path(dir, "book.cbz");
    writeZip(book, {{"p/10.png", b}, {"__MACOSX/p/._2.png", junk}, {"p/2.png", a}, {".DS_Store", junk}, {"p/readme.txt", junk},
                    {"p/.hidden/3.png", a}, {K("한글 이름.png"), a}});
    const AlbumPtr album = Album::open({book});
    CHECK(album->isArchive);
    std::vector<wxString> found = names(album);
    REQUIRE(found.size() == 3);
    const auto korean = std::find(found.begin(), found.end(), K("한글 이름.png"));
    REQUIRE(korean != found.end());
    const int koreanIndex = int(korean - found.begin());
    found.erase(korean);
    // Where Hangul sorts relative to Latin depends on the locale; numbers always sort by value.
    CHECK(found == list({"p/2.png", "p/10.png"}));
    const auto all = names(album);
    const int two = int(std::find(all.begin(), all.end(), "p/2.png") - all.begin());
    const int ten = int(std::find(all.begin(), all.end(), "p/10.png") - all.begin());
    CHECK(album->originalData(ten).vector() == b);
    // Reading backwards reopens the archive.
    CHECK(album->originalData(two).vector() == a);
    const Picture picture = album->load(ten);
    CHECK_EQ(picture.width, 5);
    CHECK_EQ(picture.height, 3);
    // An independent reader shares pages and entry identity.
    const AlbumPtr other = album->independentReader();
    CHECK(other->pages == album->pages);
    CHECK(other->originalData(two).vector() == a);
    const wxString extracted = other->extractOriginal(koreanIndex);
    CHECK_EQ(fileName(extracted), K("한글 이름.png"));
    CHECK(Bytes::map(extracted).vector() == a);
}

TEST(Core, arrangeGroupsRawAndKeepsFocus) {
    const wxString dir = Test::tempDir();
    write(dir, "a.jpg", jpegOf(solid(2, 2, *wxRED)));
    writeImage(dir, "b.png", 8, 8);
    write(dir, "a.psd", psd(1, 1, {0xff010203u}));
    const AlbumPtr album = Album::open({dir});
    REQUIRE(album->pages.size() == 3);
    const Page document = album->pages[1];
    CHECK_EQ(document.name, wxString("a.psd"));
    const AlbumPtr grouped = album->arranged(PageOrder::name, false, true, document);
    CHECK(names(grouped) == list({"a.jpg", "b.png"}));
    CHECK_EQ(grouped->start, 0); // the JPEG of the hidden document
    // Largest first; the focused page stays selected.
    const AlbumPtr bySize = album->arranged(PageOrder::bytes, true, false, album->pages[2]);
    for (size_t i = 1; i < bySize->pages.size(); ++i) CHECK(bySize->pages[i - 1].bytes >= bySize->pages[i].bytes);
    CHECK_EQ(bySize->pages[size_t(bySize->start)].name, wxString("b.png"));
}

TEST(Core, adjacentFoldersAndArchives) {
    const wxString dir = Test::tempDir();
    for (const char *name : {"vol 1", "vol 2", "vol 10"}) {
        mkdir(path(dir, name));
        writeImage(path(dir, name), "1.png", 2, 2);
    }
    writeZip(path(dir, "vol 3.zip"), {{"1.png", png(2, 2)}});
    const AlbumPtr album = Album::open({path(dir, "vol 2")});
    CHECK_EQ(fileName(album->adjacent(1)), wxString("vol 3.zip"));
    CHECK_EQ(fileName(album->adjacent(-1)), wxString("vol 1"));
    CHECK(Album::open({path(dir, "vol 10")})->adjacent(1).empty());
}

TEST(Core, decodeSizesFollowTheMacApp) {
    // 48 MP, above the 32 MP display limit.
    const int native = DecodeSize::original().longestEdge(8000, 6000);
    CHECK(native < 8000 && native > 6500);
    CHECK_EQ(DecodeSize::fitting(800, 600).longestEdge(8000, 6000), 800);
    CHECK_EQ(DecodeSize::thumbnail(200).longestEdge(8000, 6000), 200);
    CHECK_EQ(DecodeSize::fitting(1000, std::numeric_limits<double>::infinity()).longestEdge(500, 2000), 2000);
}

TEST(Core, shortcutsResolveToTheirCommands) {
    std::set<wxString> seen;
    for (Action action : Shortcuts::allActions()) {
        CHECK(!Shortcuts::label(action).empty());
        for (const wxString &key : Shortcuts::keys(action)) {
            CHECK(!seen.count(key));
            seen.insert(key);
            const Action *bound = Shortcuts::binding(key);
            CHECK(bound && *bound == action);
        }
    }
#ifdef __WXOSX__
    CHECK(Shortcuts::displayKeys(Action::fullscreen) == list({"Ctrl+⌘+F", "⌥+Enter", "F11"}));
#else
    CHECK(Shortcuts::displayKeys(Action::fullscreen) == list({"Alt+Enter", "F11"}));
#endif
    auto chord = [](int code, bool ctrl = false, bool alt = false, bool shift = false) {
        Shortcuts::Keys keys;
        keys.keyCode = code;
        keys.ctrl = ctrl;
        keys.alt = alt;
        keys.shift = shift;
        return Shortcuts::chord(keys);
    };
    CHECK_EQ(chord('O', true), wxString("Ctrl+O"));
    CHECK_EQ(chord('*', false, false, true), wxString("Shift+8"));
    CHECK_EQ(chord(WXK_NUMPAD_MULTIPLY), wxString("*"));
    CHECK_EQ(chord(WXK_NUMPAD5), wxString("Num5"));
    CHECK_EQ(chord(WXK_NUMPAD2), wxString("2"));
    CHECK_EQ(chord(WXK_NUMPAD_DECIMAL), wxString("Num."));
    CHECK_EQ(chord(WXK_RIGHT, false, true, true), K("⌥+Shift+→"));
    CHECK_EQ(chord('~', false, false, true), wxString("Shift+`"));
    CHECK_EQ(chord('+', false, false, true), wxString("Shift+="));
    CHECK_EQ(chord(WXK_RETURN), wxString("Enter"));
    CHECK_EQ(chord('F', false, true), K("⌥+F"));
    CHECK_EQ(chord(WXK_INSERT, true), wxString("Ctrl+Insert"));
    CHECK_EQ(chord(WXK_F11), wxString("F11"));
    REQUIRE(Shortcuts::binding("Shift+8"));
    CHECK(*Shortcuts::binding("Shift+8") == Action::actual);
    REQUIRE(Shortcuts::binding("Num."));
    CHECK(*Shortcuts::binding("Num.") == Action::next);
    CHECK(!Shortcuts::binding("Ctrl+Shift+F12"));
    // Shown to people the way their system writes keys.
#ifndef __WXOSX__
    CHECK_EQ(Text::displayChord(K("⌥+F")), wxString("Alt+F"));
    CHECK(Text::displayChord(K("⌘+O")).empty());
#endif
}

TEST(Core, fileOperationsKeepBothFiles) {
    const wxString source = Test::tempDir() + "/source", shelf = Test::tempDir() + "/shelf";
    mkdir(source);
    mkdir(shelf);
    const wxString file = writeImage(source, "cat.png", 2, 2);
    const wxString first = FileOps::transfer(file, shelf, false);
    const wxString second = FileOps::transfer(file, shelf, false);
    CHECK_EQ(fileName(first), wxString("cat.png"));
    CHECK_EQ(fileName(second), wxString("cat (2).png"));
    CHECK_THROWS(FileOps::transfer(first, shelf, true));
    writeImage(source, "dog.png", 2, 2);
    CHECK_THROWS(FileOps::rename(Page::local(file), "dog.png"));
    CHECK_THROWS(FileOps::rename(Page::local(file), "a/b.png"));
    const wxString renamed = FileOps::rename(Page::local(file), "kitten.png");
    CHECK(exists(renamed) && !exists(file));
    FileOps::moveBack(renamed, file);
    CHECK(exists(file) && !exists(renamed));
    // A case-only rename works on case-insensitive file systems too.
    const wxString upper = FileOps::rename(Page::local(file), "CAT.png");
    CHECK_EQ(fileName(upper), wxString("CAT.png"));
    CHECK(exists(upper));
    FileOps::moveBack(upper, file);
    // Moving back never replaces a file that took the name meanwhile.
    const wxString moved = FileOps::transfer(file, shelf, true);
    CHECK(!exists(file));
    writeImage(source, "cat.png", 3, 3);
    CHECK_THROWS(FileOps::moveBack(moved, file));
    // Archive pages cannot be changed in place.
    Page entry;
    entry.name = "a.png";
    entry.entry = 0;
    CHECK_THROWS(FileOps::requireFile(entry));
    // Permanent deletion.
    FileOps::remove(Page::local(path(source, "dog.png")), true);
    CHECK(!exists(path(source, "dog.png")));
}

TEST(Core, exclusiveWritesNeverReplace) {
    const wxString dir = Test::tempDir();
    const wxString target = path(dir, "a.bin");
    FileOps::exclusiveWrite(target, "one", 3);
    CHECK_THROWS(FileOps::exclusiveWrite(target, "two", 3));
    CHECK(Bytes::map(target).vector() == Data({'o', 'n', 'e'}));
    const wxString numbered = FileOps::writeToAvailable(target, [](const wxString &to) { FileOps::exclusiveWrite(to, "two", 3); });
    CHECK_EQ(fileName(numbered), wxString("a (2).bin"));
    const wxString other = path(dir, "b.bin");
    FileOps::exclusiveCopy(target, other);
    CHECK_THROWS(FileOps::exclusiveCopy(target, other));
    FileOps::exclusiveMove(numbered, path(dir, "c.bin"));
    CHECK(!exists(numbered) && exists(path(dir, "c.bin")));
    CHECK_THROWS(FileOps::exclusiveMove(path(dir, "c.bin"), other));
}

TEST(Core, readingPositionsResumeFoldersAndArchives) {
    const wxString dir = Test::tempDir();
    for (const char *name : {"1.png", "2.png", "3.png"}) writeImage(dir, name, 2, 2);
    const AlbumPtr album = Album::open({dir});
    ReadingPositions::save(album->pages[2], *album);
    CHECK_EQ(ReadingPositions::page({dir}), wxString("3.png"));
    // An image chosen directly opens as chosen.
    CHECK(ReadingPositions::page({path(dir, "1.png")}).empty());
    Store::setFlag("resumePosition", false);
    CHECK(ReadingPositions::page({dir}).empty());
    Store::setFlag("resumePosition", true);
    // Explicit selections are not recorded.
    const AlbumPtr picked = Album::open({path(dir, "1.png"), path(dir, "2.png")});
    ReadingPositions::save(picked->pages[0], *picked);
    CHECK_EQ(ReadingPositions::page({dir}), wxString("3.png"));
    // Archives remember their entry name.
    writeZip(path(dir, "book.zip"), {{"a.png", png(2, 2)}, {"b.png", png(2, 2)}});
    const AlbumPtr book = Album::open({path(dir, "book.zip")});
    ReadingPositions::save(book->pages[1], *book);
    CHECK_EQ(ReadingPositions::page({path(dir, "book.zip")}), wxString("b.png"));
}

TEST(Core, bookmarksAndRecentItems) {
    // Only items that still exist are offered.
    const wxString dir = Test::tempDir();
    std::vector<wxString> items;
    for (int i = 0; i < 12; ++i) items.push_back(writeImage(dir, wxString::Format("item%d.png", i), 2, 2));
    for (const wxString &item : items) RecentItems::note(item);
    RecentItems::note(path(dir, "missing.png"));
    const auto recent = RecentItems::all();
    REQUIRE(recent.size() == 9);
    CHECK(Text::samePath(recent.front(), items[11]));
    RecentItems::note(items[5]);
    CHECK(Text::samePath(RecentItems::all().front(), items[5]));
    RecentItems::clear();
    CHECK(RecentItems::all().empty());
    Bookmarks::add({"/tmp/book.zip", "b.png"});
    Bookmarks::add({"/tmp/book.zip", "c.png"});
    const auto saved = Bookmarks::all();
    REQUIRE(!saved.empty());
    CHECK_EQ(saved.front().name, wxString("c.png"));
    CHECK_EQ(saved.front().path, wxString("/tmp/book.zip"));
}

TEST(Core, staleExtractionsAreRemoved) {
    const wxString root = Test::tempDir();
    mkdir(path(root, "TView-old"));
    mkdir(path(root, "Other"));
    writeImage(path(root, "TView-old"), "a.png", 2, 2);
    TemporaryFiles::purge(root, 86400, wxDateTime::Now());
    CHECK(wxFileName::DirExists(path(root, "TView-old")));
    TemporaryFiles::purge(root, 86400, wxDateTime::Now() + wxTimeSpan::Days(2));
    CHECK(!wxFileName::DirExists(path(root, "TView-old")));
    CHECK(wxFileName::DirExists(path(root, "Other")));
}

TEST(Core, wallpaperCopiesAreReusedAndPruned) {
    const wxString source = Test::tempDir() + "/source", store = Test::tempDir() + "/store";
    mkdir(source);
    mkdir(store);
    const wxString a = writeImage(source, "a.png", 2, 2, *wxRED);
    const wxString first = Wallpapers::store(a, store);
    CHECK_EQ(Wallpapers::store(a, store), first);
    std::vector<wxString> copies;
    for (int i = 0; i < 4; ++i) copies.push_back(Wallpapers::store(writeImage(source, wxString::Format("w%d.png", i), 3 + i, 2), store));
    // Explicit ages: the first copy is the oldest, then w0 … w3.
    const wxDateTime now = wxDateTime::Now();
    age(first, now - wxTimeSpan::Hour());
    for (int i = 0; i < 4; ++i) age(copies[size_t(i)], now - wxTimeSpan::Seconds(100 - i));
    Wallpapers::prune(store, 2, {first});
    CHECK(exists(first)); // in use, though oldest
    CHECK(exists(copies[3]) && exists(copies[2]));
    CHECK(!exists(copies[1]) && !exists(copies[0]));
}
