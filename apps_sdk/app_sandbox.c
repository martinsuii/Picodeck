// ****************************************************************************
//
//              PicoDeck custom app — filesystem policy wrappers
//
//   Linked with --wrap=File*/Find*/Dir*/Disk config calls. Apps may read most
//   of the SD card, but /Conf, /Apps (except their own pubdata folder) and
//   root WiFi credential files are hidden. All writes/creates/deletes are
//   limited to /apps/<id>/pubdata/. This is an SDK guard, not an MPU sandbox.
//
// ****************************************************************************

#include <stdarg.h>
#include "include.h"

extern Bool __real_FileOpen(sFile* file, const char* path);
extern Bool __real_FileCreate(sFile* file, const char* path);
extern Bool __real_FileDelete(const char* path);
extern Bool __real_DirCreate(const char* path);
extern Bool __real_FileMove(const char* oldpath, const char* newpath);
extern Bool __real_FindOpen(sFile* find, const char* path);
extern Bool __real_FileExist(const char* path);
extern Bool __real_FileInfo(const char* path, sFileInfo* info);
extern u32  __real_GetFileSize(const char* path);
extern u8   __real_GetFileAttr(const char* path);
extern Bool __real_SetFileAttr(const char* path, u8 attr);
extern u16  __real_GetFileTime(const char* path);
extern u16  __real_GetFileDate(const char* path);
extern Bool __real_SetFileTime(const char* path, u16 time);
extern Bool __real_SetFileDate(const char* path, u16 date);
extern Bool __real_SetFileSize(sFile* file, u32 size);
extern u32  __real_FileWrite(sFile* file, const void* buf, u32 num);
extern void __real_FilePrintChar(sFile* file, char ch);
extern u32  __real_FilePrintText(sFile* file, const char* txt);
extern u32  __real_FilePrintArg(sFile* file, const char* fmt, va_list args);
extern Bool __real_FileFlush(sFile* file);
extern Bool __real_FileClose(sFile* file);

static char Lc(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

static Bool DirPrefix(const char* path, const char* prefix)
{
    int i = 0;
    while (prefix[i])
    {
        if (Lc(path[i]) != Lc(prefix[i])) return False;
        i++;
    }
    return path[i] == 0 || path[i] == '/';
}

static Bool BadPath(const char* path)
{
    if (!path || path[0] != '/') return True;
    for (const char* c = path; *c; c++)
    {
        if (*c == '\\') return True;
        if (*c == '.' && c[1] == '.' && (c == path + 1 || c[-1] == '/') &&
            (c[2] == '/' || c[2] == 0))
            return True;
    }
    return False;
}

Bool AppFsPathWritable(const char* path)
{
    if (BadPath(path)) return False;
    const char* base = AppDataPath();
    if (!base || base[0] != '/') return False;
    int i = 0;
    while (base[i])
    {
        if (!path[i] || Lc(path[i]) != Lc(base[i])) return False;
        i++;
    }
    return path[i] == 0 || path[i] == '/';
}

Bool AppFsPathReadable(const char* path)
{
    if (BadPath(path)) return False;
    if (DirPrefix(path, "/conf"))
    {
        static const char allow[] = "/conf/store.cnf";
        int i = 0;
        while (path[i] && allow[i] && Lc(path[i]) == allow[i]) i++;
        if (allow[i] == 0 && path[i] == 0) return True;
        return False;
    }
    if (DirPrefix(path, "/apps")) return AppFsPathWritable(path);
    if (DirPrefix(path, "/wifi.") || DirPrefix(path, "/wifi_")) return False;
    return True;
}

// Track read-only handles opened outside pubdata.
static sFile* g_ro[8];
static int g_ro_n;

static Bool IsRo(sFile* f)
{
    for (int i = 0; i < g_ro_n; i++) if (g_ro[i] == f) return True;
    return False;
}

static void UnRo(sFile* f)
{
    for (int i = 0; i < g_ro_n; i++)
    {
        if (g_ro[i] == f) { g_ro[i] = g_ro[--g_ro_n]; return; }
    }
}

Bool __wrap_FileOpen(sFile* file, const char* path)
{
    if (!AppFsPathReadable(path)) return False;
    if (!__real_FileOpen(file, path)) return False;
    if (!AppFsPathWritable(path))
    {
        if (g_ro_n >= (int)(sizeof(g_ro) / sizeof(g_ro[0])))
        {
            __real_FileClose(file);
            return False;
        }
        g_ro[g_ro_n++] = file;
    }
    return True;
}

Bool __wrap_FileCreate(sFile* file, const char* path)
{
    if (!AppFsPathWritable(path)) return False;
    return __real_FileCreate(file, path);
}

Bool __wrap_FileDelete(const char* path)
{
    if (!AppFsPathWritable(path)) return False;
    return __real_FileDelete(path);
}

Bool __wrap_DirCreate(const char* path)
{
    if (!AppFsPathWritable(path)) return False;
    return __real_DirCreate(path);
}

Bool __wrap_FileMove(const char* oldpath, const char* newpath)
{
    if (!AppFsPathWritable(oldpath) || !AppFsPathWritable(newpath)) return False;
    return __real_FileMove(oldpath, newpath);
}

Bool __wrap_FindOpen(sFile* find, const char* path)
{
    if (!AppFsPathReadable(path)) return False;
    return __real_FindOpen(find, path);
}

Bool __wrap_FileExist(const char* path)
{
    if (!AppFsPathReadable(path)) return False;
    return __real_FileExist(path);
}

Bool __wrap_FileInfo(const char* path, sFileInfo* info)
{
    if (!AppFsPathReadable(path)) return False;
    return __real_FileInfo(path, info);
}

u32 __wrap_GetFileSize(const char* path)
{
    if (!AppFsPathReadable(path)) return (u32)-1;
    return __real_GetFileSize(path);
}

u8 __wrap_GetFileAttr(const char* path)
{
    if (!AppFsPathReadable(path)) return ATTR_NONE;
    return __real_GetFileAttr(path);
}

Bool __wrap_SetFileAttr(const char* path, u8 attr)
{
    if (!AppFsPathWritable(path)) return False;
    return __real_SetFileAttr(path, attr);
}

u16 __wrap_GetFileTime(const char* path)
{
    if (!AppFsPathReadable(path)) return (u16)-1;
    return __real_GetFileTime(path);
}

u16 __wrap_GetFileDate(const char* path)
{
    if (!AppFsPathReadable(path)) return (u16)-1;
    return __real_GetFileDate(path);
}

Bool __wrap_SetFileTime(const char* path, u16 time)
{
    if (!AppFsPathWritable(path)) return False;
    return __real_SetFileTime(path, time);
}

Bool __wrap_SetFileDate(const char* path, u16 date)
{
    if (!AppFsPathWritable(path)) return False;
    return __real_SetFileDate(path, date);
}

Bool __wrap_SetFileSize(sFile* file, u32 size)
{
    if (IsRo(file)) return False;
    return __real_SetFileSize(file, size);
}

u32 __wrap_FileWrite(sFile* file, const void* buf, u32 num)
{
    if (IsRo(file)) return 0;
    return __real_FileWrite(file, buf, num);
}

void __wrap_FilePrintChar(sFile* file, char ch)
{
    if (!IsRo(file)) __real_FilePrintChar(file, ch);
}

u32 __wrap_FilePrintText(sFile* file, const char* txt)
{
    if (IsRo(file)) return 0;
    return __real_FilePrintText(file, txt);
}

u32 __wrap_FilePrintArg(sFile* file, const char* fmt, va_list args)
{
    if (IsRo(file)) return 0;
    return __real_FilePrintArg(file, fmt, args);
}

u32 __wrap_FilePrint(sFile* file, const char* fmt, ...)
{
    if (IsRo(file)) return 0;
    va_list ap;
    va_start(ap, fmt);
    u32 r = __real_FilePrintArg(file, fmt, ap);
    va_end(ap);
    return r;
}

Bool __wrap_FileFlush(sFile* file)
{
    if (IsRo(file)) return True;
    return __real_FileFlush(file);
}

Bool __wrap_FileClose(sFile* file)
{
    UnRo(file);
    return __real_FileClose(file);
}

Bool __wrap_SetDir(const char* path)
{
    (void)path;
    return False;
}

Bool __wrap_DiskFormat(u8 fs, u8 clust, Bool mbr, u32 magic)
{
    (void)fs; (void)clust; (void)mbr; (void)magic;
    return False;
}

Bool __wrap_SetDiskLabel(const char* label)
{
    (void)label;
    return False;
}

void __wrap_DiskUnmount(void) {}
