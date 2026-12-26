#include "firmware_metadata.h"

#include "display.h"
#include "firmware_metadata_detail.h"
#include "idf/launcher_platform.h"
#include "mykeyboard.h"
#include "sd_functions.h"
#include "ui_text.h"

namespace {
using namespace firmware_metadata_detail;
constexpr char rootDir[] = "/.material-meta";
constexpr char categoryDir[] = "/.material-meta/categories";
constexpr char assignmentDir[] = "/.material-meta/apps";

struct Category {
    String id;
    String name;
};

bool sdReady() { return sdcardMounted || setupSdCard(); }

bool ensureDir(const char *p) {
    if (SDM.mkdir(p)) return true;
    File f = SDM.open(p, FILE_READ);
    bool ok = f && f.isDirectory();
    if (f) f.close();
    return ok;
}

bool ensureDirs() {
    return sdReady() && ensureDir(rootDir) && ensureDir(categoryDir) && ensureDir(assignmentDir);
}

bool removeIfExists(const String &p) {
    return !SDM.exists(p) || SDM.remove(p);
}

String categoryPath(const String &id) {
    return String(categoryDir) + "/" + id + ".cat";
}

String assignmentPath(const String &key) {
    return String(assignmentDir) + "/" + key + ".cat";
}

String readMeta(const String &p, size_t maxLen) {
    File f = SDM.open(p, FILE_READ);
    // A reset between the two rename operations leaves the previous complete
    // value as .bak. A .tmp file is never accepted as committed data.
    if (!f && SDM.exists(p + ".bak")) f = SDM.open(p + ".bak", FILE_READ);
    if (!f || f.isDirectory() || !f.size() || f.size() > maxLen) return "";
    char buf[maxNameBytes + 1];
    size_t len = f.size();
    if (len > sizeof(buf) - 1 || f.read(reinterpret_cast<uint8_t *>(buf), len) != len) return "";
    f.close();
    for (size_t i = 0; i < len; ++i) if (!buf[i]) return "";
    buf[len] = '\0';
    return String(buf);
}

bool writeMeta(const String &p, const String &value) {
    if (!ensureDirs() || value.isEmpty() || value.length() > maxNameBytes) return false;
    const String bak = p + ".bak", tmp = p + ".tmp";
    if (!removeIfExists(tmp)) return false;
    // Recover an interrupted previous update before preparing a new one.
    if (!SDM.exists(p) && SDM.exists(bak) && !SDM.rename(bak, p)) return false;
    if (!removeIfExists(bak)) return false;
    File f = SDM.open(tmp, FILE_WRITE);
    if (!f) return false;
    bool ok = f.write(reinterpret_cast<const uint8_t *>(value.c_str()), value.length()) == value.length();
    f.flush();
    f.close();
    if (!ok || readMeta(tmp, maxNameBytes) != value) {
        removeIfExists(tmp);
        return false;
    }
    const bool replacing = SDM.exists(p);
    if (replacing && !SDM.rename(p, bak)) return false;
    if (!SDM.rename(tmp, p)) {
        if (replacing) SDM.rename(bak, p);
        return false;
    }
    // A stale backup is harmless (reads prefer p); next write removes it.
    removeIfExists(bak);
    return true;
}

bool deleteMeta(const String &p) {
    // Drop backups before the primary to prevent resurrecting a deleted value.
    return removeIfExists(p + ".tmp") && removeIfExists(p + ".bak") && removeIfExists(p);
}

String readAssignment(const String &sourcePath) {
    const String key = firmwareMetadataKey(sourcePath);
    if (key.isEmpty() || !sdReady()) return "";
    String id = readMeta(assignmentPath(key), 8);
    return validId(id.c_str()) ? id : String();
}

std::vector<Category> listCategories() {
    std::vector<Category> result;
    if (!sdReady()) return result;
    File dir = SDM.open(categoryDir, FILE_READ);
    if (!dir || !dir.isDirectory()) return result;
    while (result.size() < maxCategories) {
        File entry = dir.openNextFile();
        if (!entry) break;
        String leaf = entry.name();
        bool file = !entry.isDirectory();
        entry.close();
        leaf = leaf.substring(leaf.lastIndexOf('/') + 1);
        // Include recoverable .bak-only category files, without duplicates.
        if (!file || !(leaf.endsWith(".cat") || leaf.endsWith(".cat.bak"))) continue;
        String id = leaf.substring(0, leaf.indexOf('.'));
        if (!validId(id.c_str())) continue;
        bool duplicate = false;
        for (const Category &cat : result) if (cat.id == id) { duplicate = true; break; }
        if (duplicate) continue;
        String name = firmwareCategoryName(id);
        if (!name.isEmpty()) result.push_back({id, name});
    }
    dir.close();
    return result;
}

bool nameAvailable(const String &name, const std::vector<Category> &categories, const String &except = "") {
    if (!validName(name.c_str())) return false;
    for (const Category &cat : categories) {
        if (cat.id != except && cat.name.equalsIgnoreCase(name)) return false;
    }
    return true;
}

void metadataError() {
    displayError(ML_TEXT("Metadata not saved", "Ошибка сохранения метаданных"));
}

String askCategoryName(const String &old = "") {
    String name = keyboard(old, maxNameBytes, ML_TEXT("Category name", "Название категории"));
    name.trim();
    if (name == String(KEY_ESCAPE)) return "";
    return name;
}

String createCategory() {
    if (!ensureDirs()) { metadataError(); return ""; }
    const auto categories = listCategories();
    if (categories.size() >= maxCategories) {
        displayError(ML_TEXT("Category limit reached (24)", "Максимум 24 категории"));
        return "";
    }
    String name = askCategoryName();
    if (name.isEmpty()) return "";
    if (!nameAvailable(name, categories)) {
        displayError(ML_TEXT("Invalid or duplicate name", "Неверное или занятое имя"));
        return "";
    }
    // Random 32-bit persistent IDs are independent of names. Deleting and
    // recreating a same-named category does not restore old associations.
    for (int attempt = 0; attempt < 8; ++attempt) {
        char buf[9];
        hexString(esp_random(), buf, 8);
        String id(buf);
        const String path = categoryPath(id);
        if (SDM.exists(path) || SDM.exists(path + ".bak")) continue;
        if (writeMeta(path, name)) return id;
        break;
    }
    metadataError();
    return "";
}

bool assignCategory(const String &sourcePath, const String &id) {
    const String key = firmwareMetadataKey(sourcePath);
    if (key.isEmpty() || !ensureDirs()) return false;
    if (id.isEmpty()) return deleteMeta(assignmentPath(key));
    if (firmwareCategoryName(id).isEmpty()) return false;
    return writeMeta(assignmentPath(key), id);
}

bool renameCategory(const Category &cat, const std::vector<Category> &categories) {
    String name = askCategoryName(cat.name);
    if (name.isEmpty() || name == cat.name) return false;
    if (!nameAvailable(name, categories, cat.id)) {
        displayError(ML_TEXT("Invalid or duplicate name", "Неверное или занятое имя"));
        return false;
    }
    if (writeMeta(categoryPath(cat.id), name)) return true;
    metadataError();
    return false;
}

bool deleteCategory(const String &id) {
    bool confirm = false;
    std::vector<Option> choices = {
        {ML_TEXT("Cancel", "Отмена"), []() {}},
        {ML_TEXT("Delete category only", "Удалить только категорию"), [&]() { confirm = true; }}
    };
    loopOptions(choices);
    if (!confirm) return false;
    if (deleteMeta(categoryPath(id))) return true;
    metadataError();
    return false;
}
}

String firmwareMetadataKey(const String &sourcePath) {
    char key[19];
    return firmware_metadata_detail::makeKey(sourcePath.c_str(), key) ? String(key) : String();
}

String firmwareCategoryName(const String &id) {
    if (!validId(id.c_str()) || !sdReady()) return "";
    String name = readMeta(categoryPath(id), maxNameBytes);
    return validName(name.c_str()) ? name : String();
}

String firmwareCategoryFor(const String &sourcePath) {
    String id = readAssignment(sourcePath);
    return firmwareCategoryName(id).isEmpty() ? String() : id;
}

bool firmwareCategoryMatches(const String &sourcePath, const String &filter) {
    if (filter.isEmpty()) return true; // Default /favs page does no metadata I/O.
    String id = readAssignment(sourcePath);
    if (filter == "0") return id.isEmpty() || firmwareCategoryName(id).isEmpty();
    return id == filter; // Selected named category was validated in the filter menu.
}

bool firmwareNormalizeCategoryFilter(String &filter) {
    if (filter.isEmpty() || filter == "0" || !firmwareCategoryName(filter).isEmpty()) return false;
    filter = "";
    return true;
}

bool firmwareChooseCategoryFilter(String &filter) {
    if (!sdReady()) { metadataError(); return false; }
    String selected = filter;
    bool changed = false;
    const auto categories = listCategories();
    int index = filter == "0" ? 1 : 0;
    const Category *current = nullptr;
    std::vector<Option> opts = {
        {ML_TEXT("All categories", "Все категории"), [&]() { selected = ""; }},
        {ML_TEXT("Uncategorized", "Без категории"), [&]() { selected = "0"; }}
    };
    for (const Category &cat : categories) {
        if (cat.id == filter) {
            index = opts.size();
            current = &cat;
        }
        opts.push_back({cat.name, [&selected, &cat]() { selected = cat.id; }});
    }
    opts.push_back({ML_TEXT("New category", "Новая категория"), [&]() {
        String id = createCategory();
        if (!id.isEmpty()) selected = id;
    }});
    // Edit the currently open category in the same selector, no separate tab.
    if (current) {
        opts.push_back({ML_TEXT("Rename category", "Переименовать категорию"), [&]() {
            changed = renameCategory(*current, categories);
        }});
        opts.push_back({ML_TEXT("Delete category", "Удалить категорию"), [&]() {
            if (deleteCategory(current->id)) selected = "";
        }});
    }
    opts.push_back({ML_TEXT("Back", "Назад"), []() {}});
    loopOptions(index, opts);
    firmwareNormalizeCategoryFilter(selected);
    changed |= selected != filter;
    filter = selected;
    return changed;
}

bool firmwareSetCategory(const String &path, const String &id) {
    return assignCategory(path, id == "0" ? String() : id);
}

void firmwareAssignCategoryMenu(const String &sourcePath) {
    if (firmwareMetadataKey(sourcePath).isEmpty() || !sdReady()) { metadataError(); return; }
    const auto categories = listCategories();
    const String current = firmwareCategoryFor(sourcePath);
    String selected;
    bool assign = false;
    int index = 0;
    std::vector<Option> opts = {
        {ML_TEXT("Uncategorized", "Без категории"), [&]() { selected = ""; assign = true; }}
    };
    for (const Category &cat : categories) {
        if (cat.id == current) index = opts.size();
        opts.push_back({cat.name, [&]() { selected = cat.id; assign = true; }});
    }
    opts.push_back({ML_TEXT("New category", "Новая категория"), [&]() {
        selected = createCategory();
        assign = !selected.isEmpty();
    }});
    opts.push_back({ML_TEXT("Back", "Назад"), []() {}});
    loopOptions(index, opts);
    if (assign && selected != current && !assignCategory(sourcePath, selected)) metadataError();
}
