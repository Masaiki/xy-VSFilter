/* 
 *	Copyright (C) 2003-2006 Gabest
 *	http://www.gabest.org
 *
 *  This Program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2, or (at your option)
 *  any later version.
 *   
 *  This Program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 *  GNU General Public License for more details.
 *   
 *  You should have received a copy of the GNU General Public License
 *  along with GNU Make; see the file COPYING.  If not, write to
 *  the Free Software Foundation, 675 Mass Ave, Cambridge, MA 02139, USA. 
 *  http://www.gnu.org/copyleft/gpl.html
 *
 */

#include "stdafx.h"
#include <algorithm>
#include "TextFile.h"
#include "GFN.h"
#include "xy_logger.h"

TCHAR* G_EXTTYPESTR[] = 
{
    _T("srt"), _T("sub"), _T("smi"), _T("psb"), 
    _T("ssa"), _T("ass"), _T("idx"), _T("usf"), 
    _T("xss"), _T("txt"), _T("ssf"), _T("rt"), _T("sup"),
    _T("vtt"), _T("lrc"), _T("ttml")
};

#define WEBSUBEXT _T(".wse")

static int SubFileCompare(const void* elem1, const void* elem2)
{
    const SubFile* file1 = ((const SubFile*)elem1);
    const SubFile* file2 = ((const SubFile*)elem2);

    int rv = file1->path_order - file2->path_order;
    rv = rv ? rv : file1->ext_order - file2->ext_order;
    rv = rv ? rv : file2->extra_name.IsEmpty() - file1->extra_name.IsEmpty();
    rv = rv ? rv : file1->extra_name.CompareNoCase(file2->extra_name);
    return rv;
}

class ExtSupport
{
public:
    explicit ExtSupport(const CString& load_ext_list)
    {
        for (const auto* ext : G_EXTTYPESTR) ext_map[CString(ext)] = -1;
        for (int i = 0, start = 0; start >= 0; ++i) {
            CString ext = load_ext_list.Tokenize(_T(";"), start);
            ext.Trim();
            ext.MakeLower();
            int order;
            if (ext_map.Lookup(ext, order) && order == -1) ext_map[ext] = i;
        }
    }

    int ext_support_order(const CString& ext) const
    {
        int tmp = 0;
        return ext_map.Lookup(ext, tmp) ? tmp : -1;
    }
    CAtlMap<CString, int, CStringElementTraits<CString>> ext_map;
};

CString SubtitleSearchBase(const CString& path)
{
    const int name = (std::max)(path.ReverseFind('/'), path.ReverseFind('\\')) + 1;
    const int dot = path.ReverseFind('.');
    return dot > name ? path.Left(dot) : path;
}

void GetSubFileNames(CString fn, CAtlArray<CString>& paths, CString load_ext_list, CAtlArray<SubFile>& ret)
{
    XY_LOG_INFO(XY_LOG_VAR_2_STR(fn.GetString())<<XY_LOG_VAR_2_STR(paths.GetCount())<<XY_LOG_VAR_2_STR(load_ext_list.GetString()));

    ret.RemoveAll();

    fn.Replace('\\', '/');

    bool fWeb = false;
    {
        //int i = fn.Find(_T("://"));
        int i = fn.Find(_T("http://"));
        if(i > 0) {fn = _T("http") + fn.Mid(i); fWeb = true;}
    }

    const int name = fn.ReverseFind('/') + 1;
    const CString orgpath = fn.Left(name);
    const CString title = SubtitleSearchBase(fn).Mid(name);
    if (title.IsEmpty()) return;
    const ExtSupport ext_support(load_ext_list);

    if(!fWeb)
    {
        WIN32_FIND_DATA wfd;
        for(size_t k = 0; k < paths.GetCount(); k++)
        {
            CString path = paths[k];
            path.Replace('\\', '/');

            const int l = path.GetLength();
            if(l > 0 && path[l-1] != '/') path += '/';

            if(path.Find(':') == -1 && path.Find(_T("//")) != 0) path = orgpath + path;

            path.Replace(_T("/./"), _T("/"));
            path.Replace('/', '\\');

            HANDLE hFile = FindFirstFile(path + title + _T(".*"), &wfd);
            if (hFile == INVALID_HANDLE_VALUE) continue;
            do {
                if (wfd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                const CString candidate = wfd.cFileName;
                const int dot = candidate.ReverseFind('.');
                // Windows also matches the extensionless video itself against title.*.
                if (dot < title.GetLength()) continue;
                CString ext = candidate.Mid(dot + 1);
                const int order = ext_support.ext_support_order(ext.MakeLower());
                if (order < 0) continue;

                SubFile file;
                file.full_file_name = path + candidate;
                if (dot > title.GetLength())
                    file.extra_name = candidate.Mid(title.GetLength() + 1, dot - title.GetLength() - 1);
                file.ext_order = order;
                file.path_order = k;
                ret.Add(file);
            } while (FindNextFile(hFile, &wfd));
            FindClose(hFile);
        }
    }
    else if(name > 7)
    {
        CWebTextFile wtf; // :)
        if(wtf.Open(orgpath + title + WEBSUBEXT))
        {
            CString fn;
            while(wtf.ReadString(fn) && fn.Find(_T("://")) >= 0)
            {
                SubFile f;
                f.full_file_name = fn;
                f.extra_name = fn.Mid(fn.ReverseFind('/')+1);
                f.ext_order = MAXINT32;
                f.path_order = MAXINT32;
                ret.Add(f);
            }
        }
    }

    // sort files, this way the user can define the order (movie.00.English.srt, movie.01.Hungarian.srt, etc)

    qsort(ret.GetData(), ret.GetCount(), sizeof(SubFile), SubFileCompare);
}
