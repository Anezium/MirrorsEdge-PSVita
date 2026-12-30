#pragma once

#include "core/me_save.h"
#include "core/vfs.h"
#include <stdexcept>
#include <cerrno>
#include <vector>

namespace amr::vita {
inline bool pack_present(const std::string& path) {
    errno = 0;
    if (vfs::exists(path)) return true;
    if (errno == EIO) throw std::runtime_error("Cannot inspect " + path);
    return false;
}

// Keep the shared archives alive across chapter transitions. A failed
// mount unwinds only this set, including when the constructor throws.
class BaseMount {
    std::vector<std::string> paths_;
    void add(const std::string& path, const std::string& root) {
        std::string why;
        if (!vfs::mount_pack(path, root, &why)) throw std::runtime_error(why);
        paths_.push_back(path);
    }
    void close() {
        for (auto i = paths_.rbegin(); i != paths_.rend(); ++i) vfs::unmount_pack(*i);
    }
public:
    explicit BaseMount(const std::string& root) {
        if (pack_present(root + "/loose_files.flag")) return;
        try {
            if (pack_present(root + "/common.mpk2")) {
                add(root + "/common.mpk2", root);
                add(root + "/lang.mpk2", root);
                add(root + "/sp00/graphics.mpk2", root + "/sp00");
            } else if (pack_present(root + "/base.mepak")) {
                add(root + "/base.mepak", root);
            }
        } catch (...) {
            close();
            throw;
        }
    }
    BaseMount(const BaseMount&) = delete;
    BaseMount& operator=(const BaseMount&) = delete;
    ~BaseMount() { close(); }
};

// A story chapter stores chapter-relative names. The prologue spans two
// siblings (sp01_z0 and sp01_z2), so its names start at the data root.
class ChapterMount {
    std::string path_;
public:
    ChapterMount(const std::string& root, MeChapter chapter) {
        const auto folder = root + "/" + vfs::normalize(me_chapter_id(chapter));
        if (pack_present(root + "/loose_files.flag")) return;
        path_ = folder + ".mpk2";
        if (!pack_present(path_)) {
            path_ = folder + ".mepak";
            if (!pack_present(path_)) { path_.clear(); return; }
        }
        std::string why;
        if (!vfs::mount_pack(path_, chapter == MeChapter::SP01 ? root : folder, &why))
            throw std::runtime_error(why);
    }
    ChapterMount(const ChapterMount&) = delete;
    ChapterMount& operator=(const ChapterMount&) = delete;
    ~ChapterMount() { if (!path_.empty()) vfs::unmount_pack(path_); }
};
} // namespace amr::vita
