#include "stdafx.h"
#include "SubtitleFileWatcher.h"
#include "IDirectVobSub.h"
#include <list>
#include <set>
#include <vector>

FILETIME SubtitleFileWatcher::LastWrite(const CString& path)
{
    WIN32_FILE_ATTRIBUTE_DATA info;
    if (!GetFileAttributesEx(path, GetFileExInfoStandard, &info)) return {};
    return info.ftLastWriteTime;
}

void SubtitleFileWatcher::SetFiles(Files files)
{
    for (auto file = files.begin(); file != files.end(); ) {
        // URLs cannot be monitored with local directory notifications.
        if (file->first.Find(_T("://")) >= 0) file = files.erase(file);
        else ++file;
    }
    m_files = std::move(files);
    m_refresh.Set();
}

DWORD SubtitleFileWatcher::Run(CCritSec& lock, IDirectVobSub& filter, const std::function<bool()>& reload)
{
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
    std::vector<HANDLE> handles = {m_stop, m_refresh};
    auto closeDirectories = [&] {
        for (size_t i = 2; i < handles.size(); ++i) FindCloseChangeNotification(handles[i]);
        handles.resize(2);
    };

    bool poll = false;
    bool pending = false;
    for (;;) {
        // A pending edit may be locked by the property page or an active writer.
        // Wait only for stop/refresh while deferred, then recheck the file itself.
        const DWORD count = pending ? 2 : static_cast<DWORD>(handles.size());
        const DWORD result = WaitForMultipleObjects(count, handles.data(), FALSE,
                                                     pending || poll ? 500 : INFINITE);
        if (result == WAIT_OBJECT_0) break;
        if (result == WAIT_FAILED) {
            XY_LOG_ERROR("Subtitle file wait failed: " << GetLastError());
            break;
        }

        CAutoLock guard(&lock);
        if (result == WAIT_OBJECT_0 + 1) {
            closeDirectories();
            poll = false;
            std::set<CString, PathLess> directories;
            for (const auto& file : m_files) {
                CString path = file.first;
                path.Replace('/', '\\');
                const CString directory = path.Left(path.ReverseFind('\\') + 1);
                if (!directories.insert(directory).second) continue;
                if (handles.size() == MAXIMUM_WAIT_OBJECTS) {
                    poll = true;
                    break;
                }
                HANDLE handle = FindFirstChangeNotification(directory, FALSE,
                    FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_FILE_NAME);
                if (handle == INVALID_HANDLE_VALUE) poll = true;
                else handles.push_back(handle);
            }
        } else if (result != WAIT_TIMEOUT) {
            // Rearm even when reloading is disabled. A signaled directory stays
            // signaled until FindNextChangeNotification or close.
            const size_t index = result - WAIT_OBJECT_0;
            if (!FindNextChangeNotification(handles[index])) {
                FindCloseChangeNotification(handles[index]);
                handles.erase(handles.begin() + index);
                poll = true;
            }
            // Editors often write a temporary file and rename it over the old
            // one. Batch those notifications before opening any subtitle files.
            pending = true;
            continue;
        }

        pending = false;
        bool locked = true;
        if (FAILED(filter.IsSubtitleReloaderLocked(&locked)) || locked) {
            pending = !m_files.empty();
            continue;
        }

        // Hold changed files read-only through parsing. Do not acknowledge a
        // revision until Open succeeds and publishes its new list via SetFiles.
        bool changed = false;
        std::list<CHandle> readers;
        std::vector<CString> missing;
        for (const auto& file : m_files) {
            const FILETIME current = LastWrite(file.first);
            if (!CompareFileTime(&current, &file.second)) {
                // Keep an existing zero stamp without triggering a reload.
                if (!current.dwLowDateTime && !current.dwHighDateTime) missing.push_back(file.first);
                continue;
            }
            changed = true;
            HANDLE reader = CreateFile(file.first, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                                       nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (reader == INVALID_HANDLE_VALUE) {
                const DWORD error = GetLastError();
                // A removed companion (such as .style) is a change in its own right.
                if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) {
                    missing.push_back(file.first);
                    continue;
                }
                pending = true;
                break;
            }
            readers.emplace_back(reader);
        }
        if (!changed || pending) continue;
        if (reload()) {
            // Keep watching paths omitted by a partial reload. SetFiles has
            // already requested a refresh and may have published a real stamp.
            for (const auto& path : missing) m_files.emplace(path, FILETIME{});
        } else {
            // Keep the old files and timestamps. A subsequent write can fix a parse error.
            XY_LOG_WARN("Could not reload subtitles, keeping previous streams");
        }
    }
    closeDirectories();
    return 0;
}
