/* Libretro VFS v4 implementation on Win32 file APIs for the UWP host.
   mkxp-z's libretro build routes every PHYSFS file/directory operation through
   these callbacks, so they are required for loading the game and saving. */
#include <windows.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "host.h"
#include "libretro.h"

namespace {

struct HostVfsFile {
    HANDLE h;
    char path[1024];
    uint32_t mode;
};

struct HostVfsDir {
    HANDLE h;
    WIN32_FIND_DATAW data;
    char name[1024];
    bool started;
    bool valid;
};

void* vfs_alloc(size_t n) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, n); }
void vfs_free(void* p) { if (p) HeapFree(GetProcessHeap(), 0, p); }

bool to_wide_path(const char* in, wchar_t* out, size_t out_chars) {
    if (!in || !*in || !out || out_chars < 4) return false;
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, in, -1, out, (int)out_chars - 1);
    if (n <= 0) n = MultiByteToWideChar(CP_ACP, 0, in, -1, out, (int)out_chars - 1);
    if (n <= 0) return false;
    for (int i = 0; out[i]; i++)
        if (out[i] == L'/') out[i] = L'\\';
    return true;
}

void to_utf8_name(const wchar_t* in, char* out, size_t out_bytes) {
    if (!out || out_bytes == 0) return;
    out[0] = 0;
    if (!in) return;
    int n = WideCharToMultiByte(CP_UTF8, 0, in, -1, out, (int)out_bytes, NULL, NULL);
    if (n <= 0) out[0] = 0;
}

struct retro_vfs_file_handle* vfs_open(const char* path, unsigned mode, unsigned hints) {
    (void)hints;
    wchar_t wpath[1024];
    if (!to_wide_path(path, wpath, sizeof wpath / sizeof wpath[0])) return NULL;
    if ((mode & (RETRO_VFS_FILE_ACCESS_READ | RETRO_VFS_FILE_ACCESS_WRITE)) == 0) return NULL;

    DWORD access = 0;
    DWORD disp = OPEN_EXISTING;
    if (mode & RETRO_VFS_FILE_ACCESS_READ) access |= GENERIC_READ;
    if (mode & RETRO_VFS_FILE_ACCESS_WRITE) {
        access |= GENERIC_WRITE;
        disp = (mode & RETRO_VFS_FILE_ACCESS_UPDATE_EXISTING) ? OPEN_ALWAYS : CREATE_ALWAYS;
    }
    CREATEFILE2_EXTENDED_PARAMETERS ex;
    memset(&ex, 0, sizeof ex);
    ex.dwSize = sizeof ex;
    ex.dwFileAttributes = FILE_ATTRIBUTE_NORMAL;
    ex.dwFileFlags = 0;
    HANDLE h = CreateFile2(wpath, access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, disp, &ex);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    HostVfsFile* f = (HostVfsFile*)vfs_alloc(sizeof(HostVfsFile));
    if (!f) {
        CloseHandle(h);
        return NULL;
    }
    f->h = h;
    f->mode = mode;
    snprintf(f->path, sizeof f->path, "%s", path ? path : "");
    return (struct retro_vfs_file_handle*)f;
}

const char* vfs_get_path(struct retro_vfs_file_handle* stream) {
    HostVfsFile* f = (HostVfsFile*)stream;
    return f ? f->path : NULL;
}

int vfs_close(struct retro_vfs_file_handle* stream) {
    HostVfsFile* f = (HostVfsFile*)stream;
    if (!f) return -1;
    int r = CloseHandle(f->h) ? 0 : -1;
    vfs_free(f);
    return r;
}

int64_t vfs_size(struct retro_vfs_file_handle* stream) {
    HostVfsFile* f = (HostVfsFile*)stream;
    if (!f) return -1;
    LARGE_INTEGER sz;
    if (!GetFileSizeEx(f->h, &sz)) return -1;
    return (int64_t)sz.QuadPart;
}

int64_t vfs_tell(struct retro_vfs_file_handle* stream) {
    HostVfsFile* f = (HostVfsFile*)stream;
    if (!f) return -1;
    LARGE_INTEGER zero, pos;
    zero.QuadPart = 0;
    if (!SetFilePointerEx(f->h, zero, &pos, FILE_CURRENT)) return -1;
    return (int64_t)pos.QuadPart;
}

int64_t vfs_seek(struct retro_vfs_file_handle* stream, int64_t offset, int seek_position) {
    HostVfsFile* f = (HostVfsFile*)stream;
    if (!f) return -1;
    DWORD method = FILE_BEGIN;
    if (seek_position == RETRO_VFS_SEEK_POSITION_CURRENT) method = FILE_CURRENT;
    else if (seek_position == RETRO_VFS_SEEK_POSITION_END) method = FILE_END;
    LARGE_INTEGER dist, pos;
    dist.QuadPart = offset;
    if (!SetFilePointerEx(f->h, dist, &pos, method)) return -1;
    return (int64_t)pos.QuadPart;
}

int64_t vfs_read(struct retro_vfs_file_handle* stream, void* s, uint64_t len) {
    HostVfsFile* f = (HostVfsFile*)stream;
    if (!f || (!s && len > 0)) return -1;
    uint8_t* out = (uint8_t*)s;
    uint64_t total = 0;
    while (total < len) {
        uint64_t rem = len - total;
        DWORD want = rem > 0x40000000ull ? 0x40000000u : (DWORD)rem;
        DWORD got = 0;
        if (!ReadFile(f->h, out + total, want, &got, NULL)) return -1;
        total += got;
        if (got < want) break; /* EOF */
    }
    return (int64_t)total;
}

int64_t vfs_write(struct retro_vfs_file_handle* stream, const void* s, uint64_t len) {
    HostVfsFile* f = (HostVfsFile*)stream;
    if (!f || (!s && len > 0)) return -1;
    const uint8_t* in = (const uint8_t*)s;
    uint64_t total = 0;
    while (total < len) {
        uint64_t rem = len - total;
        DWORD want = rem > 0x40000000ull ? 0x40000000u : (DWORD)rem;
        DWORD wrote = 0;
        if (!WriteFile(f->h, in + total, want, &wrote, NULL)) return -1;
        total += wrote;
        if (wrote < want) break;
    }
    return (int64_t)total;
}

int vfs_flush(struct retro_vfs_file_handle* stream) {
    HostVfsFile* f = (HostVfsFile*)stream;
    if (!f) return -1;
    return FlushFileBuffers(f->h) ? 0 : -1;
}

int vfs_remove(const char* path) {
    wchar_t wpath[1024];
    if (!to_wide_path(path, wpath, sizeof wpath / sizeof wpath[0])) return -1;
    return DeleteFileW(wpath) ? 0 : -1;
}

int vfs_rename(const char* old_path, const char* new_path) {
    wchar_t wold[1024], wnew[1024];
    if (!to_wide_path(old_path, wold, sizeof wold / sizeof wold[0])) return -1;
    if (!to_wide_path(new_path, wnew, sizeof wnew / sizeof wnew[0])) return -1;
    return MoveFileExW(wold, wnew, MOVEFILE_REPLACE_EXISTING) ? 0 : -1;
}

int64_t vfs_truncate(struct retro_vfs_file_handle* stream, int64_t length) {
    HostVfsFile* f = (HostVfsFile*)stream;
    if (!f || length < 0) return -1;
    LARGE_INTEGER pos;
    pos.QuadPart = length;
    if (!SetFilePointerEx(f->h, pos, NULL, FILE_BEGIN)) return -1;
    if (!SetEndOfFile(f->h)) return -1;
    return length;
}

int vfs_stat(const char* path, int32_t* size) {
    wchar_t wpath[1024];
    if (!to_wide_path(path, wpath, sizeof wpath / sizeof wpath[0])) return 0;
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (!GetFileAttributesExW(wpath, GetFileExInfoStandard, &fad)) return 0;
    int flags = RETRO_VFS_STAT_IS_VALID;
    if (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
        flags |= RETRO_VFS_STAT_IS_DIRECTORY;
        if (size) *size = 0;
    } else {
        uint64_t sz = ((uint64_t)fad.nFileSizeHigh << 32) | (uint64_t)fad.nFileSizeLow;
        if (size) *size = sz > 0x7FFFFFFFull ? 0x7FFFFFFF : (int32_t)sz;
    }
    if (fad.dwFileAttributes & FILE_ATTRIBUTE_READONLY) flags |= RETRO_VFS_STAT_IS_READONLY;
    return flags;
}

int vfs_stat_64(const char* path, int64_t* size) {
    wchar_t wpath[1024];
    if (!to_wide_path(path, wpath, sizeof wpath / sizeof wpath[0])) return 0;
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (!GetFileAttributesExW(wpath, GetFileExInfoStandard, &fad)) return 0;
    int flags = RETRO_VFS_STAT_IS_VALID;
    if (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
        flags |= RETRO_VFS_STAT_IS_DIRECTORY;
        if (size) *size = 0;
    } else {
        uint64_t sz = ((uint64_t)fad.nFileSizeHigh << 32) | (uint64_t)fad.nFileSizeLow;
        if (size) *size = (int64_t)sz;
    }
    if (fad.dwFileAttributes & FILE_ATTRIBUTE_READONLY) flags |= RETRO_VFS_STAT_IS_READONLY;
    return flags;
}

int vfs_mkdir(const char* dir) {
    wchar_t wdir[1024];
    if (!to_wide_path(dir, wdir, sizeof wdir / sizeof wdir[0])) return -1;
    if (CreateDirectoryW(wdir, NULL)) return 0;
    DWORD e = GetLastError();
    if (e == ERROR_ALREADY_EXISTS) {
        DWORD a = GetFileAttributesW(wdir);
        if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY)) return 0;
    }
    return -1;
}

bool dir_next(HostVfsDir* d, bool first) {
    for (;;) {
        if (first) {
            first = false;
        } else {
            if (!FindNextFileW(d->h, &d->data)) return false;
        }
        if (!wcscmp(d->data.cFileName, L".") || !wcscmp(d->data.cFileName, L"..")) continue;
        to_utf8_name(d->data.cFileName, d->name, sizeof d->name);
        if (d->name[0]) return true;
    }
}

struct retro_vfs_dir_handle* vfs_opendir(const char* dir, bool include_hidden) {
    (void)include_hidden;
    wchar_t wdir[1024], pat[1100];
    if (!to_wide_path(dir, wdir, sizeof wdir / sizeof wdir[0])) return NULL;
    size_t len = wcslen(wdir);
    if (len > 0 && (wdir[len - 1] == L'\\' || wdir[len - 1] == L'/')) {
        if (len + 2 >= sizeof pat / sizeof pat[0]) return NULL;
        wcscpy(pat, wdir);
        wcscat(pat, L"*");
    } else {
        if (len + 3 >= sizeof pat / sizeof pat[0]) return NULL;
        wcscpy(pat, wdir);
        wcscat(pat, L"\\*");
    }
    HostVfsDir* d = (HostVfsDir*)vfs_alloc(sizeof(HostVfsDir));
    if (!d) return NULL;
    d->h = FindFirstFileW(pat, &d->data);
    if (d->h == INVALID_HANDLE_VALUE) {
        vfs_free(d);
        return NULL;
    }
    d->valid = dir_next(d, true);
    d->started = false;
    if (!d->valid) {
        FindClose(d->h);
        d->h = INVALID_HANDLE_VALUE;
    }
    return (struct retro_vfs_dir_handle*)d;
}

bool vfs_readdir(struct retro_vfs_dir_handle* dirstream) {
    HostVfsDir* d = (HostVfsDir*)dirstream;
    if (!d) return false;
    if (!d->started) {
        d->started = true;
        return d->valid;
    }
    d->valid = dir_next(d, false);
    return d->valid;
}

const char* vfs_dirent_get_name(struct retro_vfs_dir_handle* dirstream) {
    HostVfsDir* d = (HostVfsDir*)dirstream;
    return (d && d->valid) ? d->name : NULL;
}

bool vfs_dirent_is_dir(struct retro_vfs_dir_handle* dirstream) {
    HostVfsDir* d = (HostVfsDir*)dirstream;
    return d && d->valid && (d->data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

int vfs_closedir(struct retro_vfs_dir_handle* dirstream) {
    HostVfsDir* d = (HostVfsDir*)dirstream;
    if (!d) return -1;
    if (d->h != INVALID_HANDLE_VALUE) FindClose(d->h);
    vfs_free(d);
    return 0;
}

struct retro_vfs_interface g_vfs = {
    vfs_get_path,
    vfs_open,
    vfs_close,
    vfs_size,
    vfs_tell,
    vfs_seek,
    vfs_read,
    vfs_write,
    vfs_flush,
    vfs_remove,
    vfs_rename,
    vfs_truncate,
    vfs_stat,
    vfs_mkdir,
    vfs_opendir,
    vfs_readdir,
    vfs_dirent_get_name,
    vfs_dirent_is_dir,
    vfs_closedir,
    vfs_stat_64
};

} /* namespace */

extern "C" int host_vfs_install(struct retro_vfs_interface_info* info) {
    if (!info) return 0;
    /* We implement VFS API v4. Reject requests for newer interfaces. */
    if (info->required_interface_version > 4) {
        host_log("vfs: core requested VFS v%u; only v4 is available", info->required_interface_version);
        return 0;
    }
    info->required_interface_version = 4;
    info->iface = &g_vfs;
    host_log("vfs: installed libretro VFS v4 (Win32: LocalState, install dir, USB)");
    return 1;
}
