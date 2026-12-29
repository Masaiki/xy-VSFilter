#include "stdafx.h"
#include <gtest/gtest.h>
#include <vector>

#include "VobSubFile.h"

namespace
{
// Every archive stores test/31.sub; see fixtures/README.md.
const wchar_t kVobSubIdx[] = L"test\\31.idx";
const wchar_t kVobSubSub[] = L"test\\31.sub";
const wchar_t kRarFixtureDir[] = L"test\\unit_test\\fixtures\\";

class VobSubFileProbe : public CVobSubFile
{
public:
    explicit VobSubFileProbe(CCritSec* lock) : CVobSubFile(lock) {}

    std::vector<BYTE> SubData()
    {
        std::vector<BYTE> data(size_t(m_sub.GetLength()));
        m_sub.SeekToBegin();
        if (!data.empty()) {
            data.resize(m_sub.Read(data.data(), UINT(data.size())));
        }
        return data;
    }
};

bool ReadWholeFile(const wchar_t* path, std::vector<BYTE>& data)
{
    CFile file;
    if (!file.Open(path, CFile::modeRead | CFile::typeBinary | CFile::shareDenyNone)) {
        return false;
    }
    data.resize(size_t(file.GetLength()));
    return data.empty() || file.Read(data.data(), UINT(data.size())) == data.size();
}

// A private directory holding "vobsub.idx" next to the archive under test, so
// CVobSubFile::Open finds no .sub file and has to fall back to ReadRar.
class VobSubRarDirectory
{
public:
    VobSubRarDirectory()
    {
        wchar_t temp[MAX_PATH] = {};
        wchar_t path[MAX_PATH] = {};
        if (GetTempPathW(_countof(temp), temp) && GetTempFileNameW(temp, L"xyr", 0, path)
                && DeleteFileW(path) && CreateDirectoryW(path, NULL)) {
            m_directory = path;
            m_directory += L'\\';
        }
    }

    ~VobSubRarDirectory()
    {
        for (const CStringW& file : m_files) {
            DeleteFileW(file);
        }
        if (!m_directory.IsEmpty()) {
            RemoveDirectoryW(m_directory);
        }
    }

    bool AddIdx()
    {
        return Add(kVobSubIdx, L"vobsub.idx");
    }

    // Copies a fixture, renaming its base name to "vobsub" but keeping the
    // extension, which is how UnRAR finds old-style .rar/.r00 volumes.
    bool AddFixture(const wchar_t* fixture, const wchar_t* extension)
    {
        return Add(CStringW(kRarFixtureDir) + fixture + extension,
                   CStringW(L"vobsub") + extension);
    }

    CString IdxPath() const
    {
        return CString(m_directory + L"vobsub.idx");
    }

    bool IsValid() const
    {
        return !m_directory.IsEmpty();
    }

private:
    bool Add(const CStringW& source, const CStringW& name)
    {
        const CStringW target = m_directory + name;
        if (!CopyFileW(source, target, TRUE)) {
            return false;
        }
        m_files.push_back(target);
        return true;
    }

    CStringW m_directory;
    std::vector<CStringW> m_files;
};

void ExpectRarMatchesSub(VobSubRarDirectory& directory)
{
    std::vector<BYTE> expected;
    ASSERT_TRUE(ReadWholeFile(kVobSubSub, expected)) << "Missing test/31.sub";

    CCritSec lock;
    VobSubFileProbe vobsub(&lock);
    ASSERT_TRUE(vobsub.Open(directory.IdxPath()));
    EXPECT_TRUE(vobsub.SubData() == expected);

    const CAtlArray<CVobSubFile::SubPos>& positions = vobsub.m_langs[0].subpos;
    ASSERT_EQ(2u, positions.GetCount());
    EXPECT_TRUE(positions[0].fValid);
    EXPECT_TRUE(positions[1].fValid);
}

TEST(VobSubRarTest, ReadsSubFromRar5Archive)
{
    VobSubRarDirectory directory;
    ASSERT_TRUE(directory.IsValid());
    ASSERT_TRUE(directory.AddIdx());
    ASSERT_TRUE(directory.AddFixture(L"vobsub_rar5", L".rar"));

    ExpectRarMatchesSub(directory);
}

TEST(VobSubRarTest, FollowsRar4VolumesAutomatically)
{
    VobSubRarDirectory directory;
    ASSERT_TRUE(directory.IsValid());
    ASSERT_TRUE(directory.AddIdx());
    ASSERT_TRUE(directory.AddFixture(L"vobsub_volumes", L".rar"));
    ASSERT_TRUE(directory.AddFixture(L"vobsub_volumes", L".r00"));
    ASSERT_TRUE(directory.AddFixture(L"vobsub_volumes", L".r01"));

    ExpectRarMatchesSub(directory);
}

TEST(VobSubRarTest, FailsWithoutPromptingForMissingVolume)
{
    VobSubRarDirectory directory;
    ASSERT_TRUE(directory.IsValid());
    ASSERT_TRUE(directory.AddIdx());
    ASSERT_TRUE(directory.AddFixture(L"vobsub_volumes", L".rar"));
    ASSERT_TRUE(directory.AddFixture(L"vobsub_volumes", L".r00"));

    CCritSec lock;
    CVobSubFile vobsub(&lock);
    EXPECT_FALSE(vobsub.Open(directory.IdxPath()));
}

TEST(VobSubRarTest, RejectsArchiveNeedingPassword)
{
    VobSubRarDirectory directory;
    ASSERT_TRUE(directory.IsValid());
    ASSERT_TRUE(directory.AddIdx());
    ASSERT_TRUE(directory.AddFixture(L"vobsub_encrypted", L".rar"));

    CCritSec lock;
    CVobSubFile vobsub(&lock);
    EXPECT_FALSE(vobsub.Open(directory.IdxPath()));
}
}
