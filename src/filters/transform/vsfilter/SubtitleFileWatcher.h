#pragma once

#include <functional>
#include <map>
#include <baseclasses/streams.h>

struct IDirectVobSub;

// The filter lock protects the file list and the corresponding subtitle streams.
// Only the worker owns the directory notification handles.
class SubtitleFileWatcher
{
public:
    using Files = std::map<CString, FILETIME>;
    static FILETIME LastWrite(const CString& path);
    void SetFiles(Files files);
    bool IsWatched(const CString& path) const { return m_files.count(path) != 0; }
    DWORD Run(CCritSec& lock, IDirectVobSub& filter, const std::function<bool()>& reload);
    void Stop() { m_stop.Set(); }

private:
    CAMEvent m_stop, m_refresh;
    Files m_files;
};
