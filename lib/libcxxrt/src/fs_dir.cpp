/**
 * @file
 * @brief std::filesystem's directory iterators, on libposix's opendir(). The toolchain's never
 *        find anything.
 */

#include <dirent.h>
#include <errno.h>
#include <filesystem>
#include <proto/fs.h>
#include <string.h>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

/** @brief Reports an error through @p out, or by throwing if it is NULL. */
static void Fail(const char *what, const fs::path &p, std::error_code ec, std::error_code *out)
{
    if (!out)
        throw fs::filesystem_error(what, p, ec);
    *out = ec;
}

/** @brief An open directory and its current entry. */
struct fs::__cxx11::_Dir {
    DIR *dir;              /**< From opendir(). */
    path base;             /**< Its path. */
    directory_entry entry; /**< The current entry. */

    /** @brief Takes over an open directory. */
    _Dir(DIR *d, const path &p) : dir(d), base(p) {}
    _Dir(const _Dir &) = delete;
    ~_Dir() { closedir(dir); }

    /** @brief Moves to the next entry; returns false at the end. */
    bool Next()
    {
        while (struct dirent *e = readdir(dir)) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
                continue;
            file_type type = e->d_type == FSD_TYPE_DIR ? file_type::directory : file_type::regular;
            entry = directory_entry(base / e->d_name, type);
            return true;
        }
        return false;
    }
};

template class std::__shared_ptr<fs::_Dir>;

/** @brief Opens a directory; returns NULL after an error, which may be none in @p out. */
static std::__shared_ptr<fs::_Dir> OpenDir(const fs::path &p, std::error_code *out)
{
    std::error_code ec;
    fs::file_status st = fs::status(p, ec);
    if (!ec && st.type() != fs::file_type::directory)
        ec = std::make_error_code(std::errc::not_a_directory);
    DIR *d = nullptr;
    if (!ec && !(d = opendir(p.c_str())))
        ec.assign(errno, std::generic_category());
    if (ec) {
        Fail("directory iterator cannot open directory", p, ec, out);
        return {};
    }
    if (out)
        out->clear();
    return std::__make_shared<fs::_Dir>(d, p);
}

namespace std::filesystem
{

directory_iterator::directory_iterator(const path &p, directory_options, error_code *ec)
    : _M_dir(OpenDir(p, ec))
{
    if (_M_dir && !_M_dir->Next())
        _M_dir.reset();
}

const directory_entry &directory_iterator::operator*() const noexcept { return _M_dir->entry; }

directory_iterator &directory_iterator::operator++()
{
    if (!_M_dir)
        Fail("cannot advance non-dereferenceable directory iterator", {},
             make_error_code(errc::invalid_argument), nullptr);
    if (!_M_dir->Next())
        _M_dir.reset();
    return *this;
}

directory_iterator &directory_iterator::increment(error_code &ec)
{
    ec.clear();
    if (!_M_dir)
        ec = make_error_code(errc::invalid_argument);
    else if (!_M_dir->Next())
        _M_dir.reset();
    return *this;
}

} /* namespace std::filesystem */

/** @brief The directories a recursive iterator is inside, outermost first. */
struct fs::recursive_directory_iterator::_Dir_stack {
    std::vector<std::__shared_ptr<_Dir>> dirs; /**< Open directories. */
    directory_options options;                 /**< Options it was opened with. */
    bool pending = true;                       /**< Enter the current entry next. */

    /** @brief Moves to the next entry, leaving directories that have ended; false at the end. */
    bool Next()
    {
        while (!dirs.empty()) {
            if (dirs.back()->Next())
                return true;
            dirs.pop_back();
        }
        return false;
    }
};

template class std::__shared_ptr<fs::recursive_directory_iterator::_Dir_stack>;

namespace std::filesystem
{

recursive_directory_iterator::recursive_directory_iterator(const path &p, directory_options options,
                                                           error_code *ec)
{
    __shared_ptr<_Dir> dir = OpenDir(p, ec);
    if (!dir || !dir->Next())
        return;
    _M_dirs = std::__make_shared<_Dir_stack>();
    _M_dirs->options = options;
    _M_dirs->dirs.push_back(std::move(dir));
}

recursive_directory_iterator::~recursive_directory_iterator() = default;

recursive_directory_iterator &
recursive_directory_iterator::operator=(const recursive_directory_iterator &) noexcept = default;

recursive_directory_iterator &
recursive_directory_iterator::operator=(recursive_directory_iterator &&) noexcept = default;

directory_options recursive_directory_iterator::options() const noexcept
{
    return _M_dirs->options;
}

int recursive_directory_iterator::depth() const noexcept
{
    return static_cast<int>(_M_dirs->dirs.size()) - 1;
}

bool recursive_directory_iterator::recursion_pending() const noexcept { return _M_dirs->pending; }

void recursive_directory_iterator::disable_recursion_pending() noexcept
{
    _M_dirs->pending = false;
}

const directory_entry &recursive_directory_iterator::operator*() const noexcept
{
    return _M_dirs->dirs.back()->entry;
}

recursive_directory_iterator &recursive_directory_iterator::increment(error_code &ec)
{
    ec.clear();
    if (!_M_dirs) {
        ec = make_error_code(errc::invalid_argument);
        return *this;
    }
    bool enter = std::exchange(_M_dirs->pending, true);
    const directory_entry &entry = **this;
    if (enter && entry.is_directory(ec) && !ec) {
        __shared_ptr<_Dir> dir = OpenDir(entry.path(), &ec);
        if (dir && dir->Next()) {
            _M_dirs->dirs.push_back(std::move(dir));
            return *this;
        }
    }
    if (ec || !_M_dirs->Next())
        _M_dirs.reset();
    return *this;
}

recursive_directory_iterator &recursive_directory_iterator::operator++()
{
    error_code ec;
    increment(ec);
    if (ec)
        throw filesystem_error("cannot increment recursive directory iterator", ec);
    return *this;
}

/* remove_all() calls this until the iterator ends; each call removes one thing. */
recursive_directory_iterator &recursive_directory_iterator::__erase(error_code *out)
{
    error_code ec;
    if (!_M_dirs)
        ec = make_error_code(errc::invalid_argument);
    while (!ec) {
        const path victim = (**this).path();
        if (is_directory(symlink_status(victim, ec)) && !ec) {
            __shared_ptr<_Dir> dir = OpenDir(victim, &ec);
            if (dir && dir->Next()) {
                _M_dirs->dirs.push_back(std::move(dir));
                continue;
            }
        }
        if (ec || (remove(victim, ec), ec))
            break;
        /* fsd lists by position, which the removal shifted: start this directory again. */
        auto &top = _M_dirs->dirs.back();
        top = OpenDir(top->base, &ec);
        if (!ec && !top->Next())
            _M_dirs->dirs.pop_back();
        if (ec || _M_dirs->dirs.empty())
            _M_dirs.reset();
        break;
    }
    if (ec)
        Fail("cannot remove all", {}, ec, out);
    else if (out)
        out->clear();
    return *this;
}

void recursive_directory_iterator::pop(error_code &ec)
{
    ec.clear();
    if (!_M_dirs) {
        ec = make_error_code(errc::invalid_argument);
        return;
    }
    _M_dirs->dirs.pop_back();
    _M_dirs->pending = true;
    if (!_M_dirs->Next())
        _M_dirs.reset();
}

void recursive_directory_iterator::pop()
{
    error_code ec;
    pop(ec);
    if (ec)
        throw filesystem_error("non-dereferenceable recursive directory iterator in pop", ec);
}

} /* namespace std::filesystem */
