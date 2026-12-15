#include "page_common.h"

#include "ui/assets/image/app_icons.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <esp_vfs_fat.h>
#include <string>
#include <sys/stat.h>
#include <utility>
#include <vector>

namespace factory::ui {
namespace {

// Keep the six-row viewport inside the circle even at its lower corners.
constexpr lv_coord_t kListY = 226;
constexpr lv_coord_t kRowWidth = 504;
constexpr lv_coord_t kRowHeight = 54;
constexpr lv_coord_t kRowGap = 8;
constexpr lv_coord_t kListHeight = 6 * kRowHeight + 5 * kRowGap;
constexpr lv_coord_t kBarWidth = 392;
constexpr size_t kPathCapacity = 256;

struct DirectoryEntry {
    std::string name;
    bool is_directory{};
    uint64_t size{};
};

struct FolderClickData {
    char path[kPathCapacity]{};
};

lv_obj_t *s_list{};
lv_obj_t *s_breadcrumb{};
lv_obj_t *s_back{};
lv_obj_t *s_summary{};
char s_current_path[kPathCapacity] = FACTORY_UI_STORAGE_ROOT;

lv_obj_t *centeredLabel(lv_obj_t *parent, const char *text, const lv_font_t *font,
                        lv_coord_t y, lv_coord_t width)
{
    lv_obj_t *label = page_ui_label(parent, text, font, BG_COLOR_WHITE);
    lv_obj_set_size(label, width, lv_font_get_line_height(font));
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(label, LV_ALIGN_TOP_MID, 0, y);
    return label;
}

bool isRootPath(const char *path)
{
    return path != nullptr && std::strcmp(path, FACTORY_UI_STORAGE_ROOT) == 0;
}

void setParentPath()
{
    if (isRootPath(s_current_path))
        return;

    char *last_separator = std::strrchr(s_current_path, '/');
    if (last_separator == nullptr || last_separator == s_current_path) {
        std::snprintf(s_current_path, sizeof(s_current_path), "%s",
                      FACTORY_UI_STORAGE_ROOT);
        return;
    }
    *last_separator = '\0';
    if (s_current_path[0] == '\0')
        std::snprintf(s_current_path, sizeof(s_current_path), "%s",
                      FACTORY_UI_STORAGE_ROOT);
}

void formatSize(uint64_t bytes, char *buffer, size_t buffer_size)
{
    if (bytes < 1024ULL) {
        std::snprintf(buffer, buffer_size, "%llu B",
                      static_cast<unsigned long long>(bytes));
    } else if (bytes < 1024ULL * 1024ULL) {
        std::snprintf(buffer, buffer_size, "%.1f KB",
                      static_cast<double>(bytes) / 1024.0);
    } else if (bytes < 1024ULL * 1024ULL * 1024ULL) {
        std::snprintf(buffer, buffer_size, "%.1f MB",
                      static_cast<double>(bytes) / (1024.0 * 1024.0));
    } else {
        std::snprintf(buffer, buffer_size, "%.1f GB",
                      static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0));
    }
}

bool readDirectory(const char *path, std::vector<DirectoryEntry> &entries)
{
    DIR *directory = opendir(path);
    if (directory == nullptr)
        return false;

    while (dirent *entry = readdir(directory)) {
        if (entry->d_name[0] == '.' &&
            (entry->d_name[1] == '\0' ||
             (entry->d_name[1] == '.' && entry->d_name[2] == '\0'))) {
            continue;
        }

        char full_path[kPathCapacity]{};
        const int written = std::snprintf(full_path, sizeof(full_path), "%s/%s",
                                          path, entry->d_name);
        if (written < 0 || static_cast<size_t>(written) >= sizeof(full_path))
            continue;

        struct stat info{};
        if (stat(full_path, &info) != 0)
            continue;

        DirectoryEntry item;
        item.name = entry->d_name;
        item.is_directory = S_ISDIR(info.st_mode);
        item.size = item.is_directory ? 0 : static_cast<uint64_t>(info.st_size);
        entries.push_back(std::move(item));
    }
    closedir(directory);

    std::sort(entries.begin(), entries.end(), [](const DirectoryEntry &left,
                                                 const DirectoryEntry &right) {
        if (left.is_directory != right.is_directory)
            return left.is_directory > right.is_directory;
        std::string left_name = left.name;
        std::string right_name = right.name;
        std::transform(left_name.begin(), left_name.end(), left_name.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        std::transform(right_name.begin(), right_name.end(), right_name.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return left_name < right_name;
    });
    return true;
}

void folderClickCleanup(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_DELETE)
        delete static_cast<FolderClickData *>(lv_event_get_user_data(event));
}

void refreshList();

void folderClicked(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED)
        return;
    const auto *data = static_cast<const FolderClickData *>(lv_event_get_user_data(event));
    if (data == nullptr)
        return;
    std::snprintf(s_current_path, sizeof(s_current_path), "%s", data->path);
    refreshList();
}

void backClicked(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED || isRootPath(s_current_path))
        return;
    setParentPath();
    refreshList();
}

void createEntryRow(const DirectoryEntry &entry, size_t index)
{
    const lv_coord_t y = index * (kRowHeight + kRowGap);
    lv_obj_t *row = page_ui_list_row(s_list, kRowWidth, kRowHeight);
    lv_obj_set_pos(row, 0, y);
    lv_obj_set_style_bg_color(row, lv_color_hex(entry.is_directory ? BG_COLOR_FOLDER : BG_COLOR_FILE), 0);
    lv_obj_set_style_bg_opa(row, entry.is_directory ? LV_OPA_80 : LV_OPA_60, 0);

    if (entry.is_directory) {
        auto *icon = page_ui_label(row, LV_SYMBOL_DIRECTORY, &lv_font_montserrat_24,
                                   BG_COLOR_MINT);
        lv_obj_align(icon, LV_ALIGN_LEFT_MID, 20, 0);
    } else {
        auto *icon = lv_image_create(row);
        lv_image_set_src(icon, &akar_icons_file);
        lv_obj_align(icon, LV_ALIGN_LEFT_MID, 16, 0);
    }

    lv_obj_t *name = page_ui_label(row, entry.name.c_str(), &lv_font_Inter_18pt_Regular_20,
                                    BG_COLOR_WHITE);
    lv_obj_set_size(name, kRowWidth - 62 - (entry.is_directory ? 60 : 128),
                    lv_font_get_line_height(&lv_font_Inter_18pt_Regular_20));
    lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
    lv_obj_align(name, LV_ALIGN_LEFT_MID, 62, 0);

    if (!entry.is_directory) {
        lv_obj_remove_flag(row, LV_OBJ_FLAG_CLICKABLE);
        char detail[24]{};
        formatSize(entry.size, detail, sizeof(detail));
        lv_obj_t *size = page_ui_label(row, detail, &lv_font_Inter_18pt_Regular_16,
                                       BG_COLOR_WHITE);
        lv_obj_set_style_text_opa(size, LV_OPA_90, 0);
        lv_obj_align(size, LV_ALIGN_RIGHT_MID, -20, 0);
        return;
    }

    lv_obj_t *arrow = page_ui_label(row, LV_SYMBOL_RIGHT, &lv_font_montserrat_24,
                                    BG_COLOR_WHITE);
    lv_obj_align(arrow, LV_ALIGN_RIGHT_MID, -20, 0);
    lv_obj_set_style_bg_color(row, lv_color_hex(BG_COLOR_FOLDER_PRESSED), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, LV_STATE_PRESSED);

    const size_t base_length = std::strlen(s_current_path);
    if (base_length + 1 + entry.name.size() >= kPathCapacity)
        return;
    auto *data = new FolderClickData{};
    std::memcpy(data->path, s_current_path, base_length);
    data->path[base_length] = '/';
    std::memcpy(data->path + base_length + 1, entry.name.c_str(), entry.name.size() + 1);
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(row, folderClicked, LV_EVENT_CLICKED, data);
    lv_obj_add_event_cb(row, folderClickCleanup, LV_EVENT_DELETE, data);
}

void refreshList()
{
    if (s_list == nullptr)
        return;
    lv_obj_clean(s_list);

    const bool root = isRootPath(s_current_path);
    lv_obj_set_flag(s_back, LV_OBJ_FLAG_HIDDEN, root);
    const char *path = root ? "Root folder" : s_current_path + std::strlen(FACTORY_UI_STORAGE_ROOT) + 1;
    lv_label_set_text(s_breadcrumb, path);

    std::vector<DirectoryEntry> entries;
    const bool readable = readDirectory(s_current_path, entries);
    lv_obj_set_flag(s_summary, LV_OBJ_FLAG_HIDDEN, entries.empty());
    if (entries.empty()) {
        const char *message = readable ? "Empty folder" : "Cannot read folder";
        if (root)
            message = readable ? "SD card is empty" : "SD card unavailable";
        lv_obj_center(page_ui_label(s_list, message, &lv_font_Inter_18pt_Regular_20, BG_COLOR_WHITE));
    } else {
        for (size_t index = 0; index < entries.size(); ++index)
            createEntryRow(entries[index], index);
        lv_label_set_text_fmt(s_summary, "%u %s", static_cast<unsigned>(entries.size()),
                              entries.size() == 1 ? "item" : "items");
    }
    lv_obj_scroll_to_y(s_list, 0, LV_ANIM_OFF);
}

void fileBackGesture(Page *, GestureDirection direction)
{
    if (direction != GESTURE_RIGHT)
        return;
    if (isRootPath(s_current_path)) {
        ui_page_switch_async(PAGE_HOME);
    } else {
        setParentPath();
        refreshList();
    }
}

void fileCreate(Page *page)
{
    if (page == nullptr || page->root == nullptr)
        return;

    std::snprintf(s_current_path, sizeof(s_current_path), "%s", FACTORY_UI_STORAGE_ROOT);

    lv_obj_t *root = page->root;
    lv_obj_remove_style_all(root);
    lv_obj_set_size(root, SCREEN_WIDTH, SCREEN_HEIGHT);
    page_ui_init_app(page);

    centeredLabel(root, "File", &lv_font_Inter_18pt_ExtraBold_36, 38, 240);
    centeredLabel(root, "SD CARD", &lv_font_Inter_18pt_Thin_16, 84, 240);

    uint64_t total_bytes = 0;
    uint64_t free_bytes = 0;
    if (esp_vfs_fat_info(FACTORY_UI_STORAGE_ROOT, &total_bytes, &free_bytes) == ESP_OK &&
        total_bytes > 0 && free_bytes <= total_bytes) {
        const uint64_t used = total_bytes - free_bytes;
        char used_text[20]{};
        char total_text[20]{};
        formatSize(used, used_text, sizeof(used_text));
        formatSize(total_bytes, total_text, sizeof(total_text));
        auto *storage = centeredLabel(root, "", &lv_font_Inter_18pt_Regular_16, 114, kBarWidth);
        lv_label_set_text_fmt(storage, "%s of %s used", used_text, total_text);

        auto *bar = page_ui_panel(root, (SCREEN_WIDTH - kBarWidth) / 2, 146,
                                  kBarWidth, 8, BG_COLOR_DARK_TEAL);
        lv_obj_set_style_bg_opa(bar, LV_OPA_40, 0);
        const lv_coord_t fill = static_cast<lv_coord_t>(used * kBarWidth / total_bytes);
        if (fill > 0)
            page_ui_panel(bar, 0, 0, fill, 8, BG_COLOR_MINT);
    }

    s_breadcrumb = centeredLabel(root, "", &lv_font_Inter_18pt_ExtraBold_24, 179, kRowWidth - 120);
    s_back = page_ui_list_row(root, 48, 48);
    lv_obj_align(s_back, LV_ALIGN_TOP_MID, -(kRowWidth - 48) / 2, 168);
    lv_obj_set_style_radius(s_back, LV_RADIUS_CIRCLE, 0);
    lv_obj_add_event_cb(s_back, backClicked, LV_EVENT_CLICKED, nullptr);
    lv_obj_center(page_ui_label(s_back, LV_SYMBOL_LEFT, &lv_font_montserrat_24, BG_COLOR_WHITE));

    s_list = lv_obj_create(root);
    lv_obj_remove_style_all(s_list);
    lv_obj_set_pos(s_list, (SCREEN_WIDTH - kRowWidth) / 2, kListY);
    lv_obj_set_size(s_list, kRowWidth + 8, kListHeight);
    lv_obj_set_style_pad_right(s_list, 8, 0);
    lv_obj_add_flag(s_list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_list, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_remove_flag(s_list, LV_OBJ_FLAG_SCROLL_CHAIN);
    lv_obj_set_scroll_dir(s_list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(s_list, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_set_style_width(s_list, 3, LV_PART_SCROLLBAR);
    lv_obj_set_style_radius(s_list, LV_RADIUS_CIRCLE, LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_color(s_list, lv_color_hex(BG_COLOR_WHITE), LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_opa(s_list, LV_OPA_50, LV_PART_SCROLLBAR);

    s_summary = centeredLabel(root, "", &lv_font_Inter_18pt_Regular_20, 622, 320);
    lv_obj_set_style_text_opa(s_summary, LV_OPA_80, 0);
    refreshList();
}

void fileDestroy(Page *)
{
    s_list = nullptr;
    s_breadcrumb = nullptr;
    s_back = nullptr;
    s_summary = nullptr;
}

void fileLeave(Page *)
{
    (void)ui_page_destroy(PAGE_FILE);
}

} // namespace
} // namespace factory::ui

extern "C" void file_page_register(void)
{
    Page page{};
    page.id = PAGE_FILE;
    page.name = "file";
    page.on_create = factory::ui::fileCreate;
    page.on_destroy = factory::ui::fileDestroy;
    page.on_leave = factory::ui::fileLeave;
    page.on_gesture = factory::ui::fileBackGesture;
    (void)ui_page_register(&page);
}





