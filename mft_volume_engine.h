#pragma once
// ============================================================================
// 可复用 NTFS MFT + USN 实时空间统计引擎头文件 (供 Phase 2 后台服务多卷管理使用)
// ============================================================================

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winioctl.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cwctype>
#include <shared_mutex>
#include <string>
#include <thread>
#include <vector>

#ifndef FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS
#define FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS 0x00400000
#endif

namespace fsbar::engine {

#pragma pack(push, 1)

struct MftRecordHeader {
    char     signature[4];
    uint16_t updateSequenceOffset;
    uint16_t updateSequenceSize;
    uint64_t logFileSeqNumber;
    uint16_t sequenceNumber;
    uint16_t hardLinkCount;
    uint16_t firstAttributeOffset;
    uint16_t flags;
    uint32_t usedSize;
    uint32_t allocatedSize;
    uint64_t baseFileRecordSegment;
    uint16_t nextAttributeId;
};

struct NtfsAttrHeader {
    uint32_t type;
    uint32_t length;
    uint8_t  nonResident;
    uint8_t  nameLength;
    uint16_t nameOffset;
    uint16_t flags;
    uint16_t attributeId;
    union {
        struct {
            uint32_t valueLength;
            uint16_t valueOffset;
            uint8_t  indexedFlag;
            uint8_t  padding;
        } resident;
        struct {
            uint64_t lowestVcn;
            uint64_t highestVcn;
            uint16_t dataRunsOffset;
            uint16_t compressionUnit;
            uint32_t padding;
            uint64_t allocatedSize;
            uint64_t dataSize;
            uint64_t initializedSize;
        } nonResidentData;
    };
};

struct NtfsStandardInfoAttr {
    uint64_t creationTime;
    uint64_t modificationTime;
    uint64_t mftModificationTime;
    uint64_t readTime;
    uint32_t fileAttributes;
};

struct NtfsFileNameAttr {
    uint64_t parentDirectory;
    uint64_t creationTime;
    uint64_t modificationTime;
    uint64_t mftModificationTime;
    uint64_t readTime;
    uint64_t allocatedSize;
    uint64_t realSize;
    uint32_t flags;
    uint32_t reparseValue;
    uint8_t  nameLength;
    uint8_t  nameNamespace;
    wchar_t  name[1];
};

#pragma pack(pop)

constexpr uint64_t kFrnIndexMask        = 0x0000FFFFFFFFFFFFULL;
constexpr uint64_t kNtfsRootDirIndex    = 5ULL;
constexpr uint64_t kMaxSanityMftIndex   = 50000000ULL;
constexpr uint32_t kAttrStandardInfo    = 0x10;
constexpr uint32_t kAttrFileName        = 0x30;
constexpr uint32_t kAttrData            = 0x80;
constexpr uint32_t kAttrEnd             = 0xFFFFFFFF;
constexpr uint16_t kMftFlagInUse        = 0x0001;
constexpr uint16_t kMftFlagDirectory    = 0x0002;
constexpr uint32_t kMinNonResDataHdrLen = 64;

struct FsNode {
    uint64_t              parentIndex   = 0;
    uint64_t              selfSize      = 0;
    uint64_t              totalSize     = 0;
    uint8_t               nameNamespace = 2;
    bool                  inUse         = false;
    bool                  isDirectory   = false;
    bool                  isReparse     = false;
    std::wstring          name;
    std::vector<uint64_t> children;
};

struct ChildEntry {
    std::wstring name;
    uint64_t     size;
    bool         isDirectory;
    float        ratio;
};

struct DataRun {
    int64_t  lcn;
    uint64_t clusterCount;
};

inline std::wstring ToLower(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) {
        return static_cast<wchar_t>(std::towlower(c));
    });
    return s;
}

class NtfsVolumeEngine {
public:
    explicit NtfsVolumeEngine(wchar_t driveLetter)
        : driveLetter_(static_cast<wchar_t>(std::towupper(driveLetter))) {}

    ~NtfsVolumeEngine() {
        StopUsnWatcher();
        if (stopEvent_ != nullptr) CloseHandle(stopEvent_);
        if (usnHandle_ != INVALID_HANDLE_VALUE) CloseHandle(usnHandle_);
        if (volumeHandle_ != INVALID_HANDLE_VALUE) CloseHandle(volumeHandle_);
    }

    NtfsVolumeEngine(const NtfsVolumeEngine&) = delete;
    NtfsVolumeEngine& operator=(const NtfsVolumeEngine&) = delete;

    bool IsReady() const { return ready_.load(std::memory_order_acquire); }
    wchar_t DriveLetter() const { return driveLetter_; }

    bool InitializeAndScan() {
        std::wstring volumePath = std::wstring(L"\\\\.\\") + driveLetter_ + L":";

        volumeHandle_ = CreateFileW(
            volumePath.c_str(),
            GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr
        );
        if (volumeHandle_ == INVALID_HANDLE_VALUE) return false;

        usnHandle_ = CreateFileW(
            volumePath.c_str(),
            GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr
        );
        stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);

        DWORD bytesReturned = 0;
        if (!DeviceIoControl(
                volumeHandle_, FSCTL_GET_NTFS_VOLUME_DATA,
                nullptr, 0, &volData_, sizeof(volData_),
                &bytesReturned, nullptr)) {
            return false;
        }
        if (volData_.BytesPerSector == 0 || volData_.BytesPerCluster == 0 ||
            volData_.BytesPerFileRecordSegment == 0) {
            return false;
        }

        QueryUsnJournalState();
        if (!ScanRawMft()) return false;
        BuildHierarchyAndAggregate();

        ready_.store(true, std::memory_order_release);
        return true;
    }

    void StartUsnWatcher() {
        if (!usnAvailable_ || usnHandle_ == INVALID_HANDLE_VALUE || stopEvent_ == nullptr) return;
        if (watcherRunning_.exchange(true)) return;
        ResetEvent(stopEvent_);
        watcherThread_ = std::thread(&NtfsVolumeEngine::UsnWatcherLoop, this);
    }

    void StopUsnWatcher() {
        if (!watcherRunning_.exchange(false)) return;
        if (stopEvent_ != nullptr) SetEvent(stopEvent_);
        if (usnHandle_ != INVALID_HANDLE_VALUE) CancelIoEx(usnHandle_, nullptr);
        if (watcherThread_.joinable()) watcherThread_.join();
    }

    bool QueryDirectory(const std::wstring& inputPath,
                        uint64_t& outDirTotalSize,
                        std::vector<ChildEntry>& outEntries,
                        size_t maxResults = 0) const {
        if (!IsReady()) return false;
        std::shared_lock lock(rwLock_);
        uint64_t dirIdx = ResolvePathLocked(inputPath);
        if (dirIdx == UINT64_MAX || dirIdx >= nodes_.size() || !nodes_[dirIdx].inUse) {
            return false;
        }

        const auto& dirNode = nodes_[dirIdx];
        outDirTotalSize = dirNode.totalSize;
        outEntries.clear();
        outEntries.reserve(dirNode.children.size());

        for (uint64_t childIdx : dirNode.children) {
            if (childIdx >= nodes_.size() || !nodes_[childIdx].inUse) continue;
            const auto& child = nodes_[childIdx];
            float ratio = (outDirTotalSize > 0)
                ? static_cast<float>(static_cast<double>(child.totalSize) / static_cast<double>(outDirTotalSize))
                : 0.0f;
            outEntries.push_back({ child.name, child.totalSize, child.isDirectory, ratio });
        }

        auto cmp = [](const ChildEntry& a, const ChildEntry& b) {
            if (a.size != b.size) return a.size > b.size;
            return a.name < b.name;
        };
        if (maxResults > 0 && outEntries.size() > maxResults) {
            std::partial_sort(outEntries.begin(), outEntries.begin() + maxResults, outEntries.end(), cmp);
            outEntries.resize(maxResults);
        } else {
            std::sort(outEntries.begin(), outEntries.end(), cmp);
        }
        return true;
    }

private:
    bool ApplyUsaFixup(uint8_t* record, uint32_t recordSize) const {
        auto* hdr = reinterpret_cast<MftRecordHeader*>(record);
        if (std::memcmp(hdr->signature, "FILE", 4) != 0) return false;
        if (hdr->updateSequenceSize < 2) return false;

        uint32_t usaEnd = static_cast<uint32_t>(hdr->updateSequenceOffset) +
                          static_cast<uint32_t>(hdr->updateSequenceSize) * 2U;
        if (usaEnd > recordSize) return false;

        auto* usa = reinterpret_cast<uint16_t*>(record + hdr->updateSequenceOffset);
        uint16_t usn = usa[0];
        constexpr uint32_t kFixupStride = 512U;

        for (uint32_t i = 1; i < hdr->updateSequenceSize; ++i) {
            uint32_t sectorEnd = i * kFixupStride - 2U;
            if (sectorEnd + 2U > recordSize) break;
            auto* sectorTail = reinterpret_cast<uint16_t*>(record + sectorEnd);
            if (*sectorTail != usn) return false;
            *sectorTail = usa[i];
        }
        return true;
    }

    std::vector<DataRun> ParseDataRuns(const uint8_t* runPtr, size_t maxLen) const {
        std::vector<DataRun> runs;
        size_t pos = 0;
        int64_t currentLcn = 0;

        while (pos < maxLen && runPtr[pos] != 0) {
            uint8_t header  = runPtr[pos++];
            uint8_t lenSize = header & 0x0F;
            uint8_t offSize = (header >> 4) & 0x0F;
            if (lenSize == 0 || lenSize > 8 || offSize > 8 || pos + lenSize + offSize > maxLen) break;

            uint64_t clusterCount = 0;
            for (uint8_t i = 0; i < lenSize; ++i) {
                clusterCount |= static_cast<uint64_t>(runPtr[pos++]) << (i * 8);
            }

            if (offSize > 0) {
                uint64_t rawDelta = 0;
                for (uint8_t i = 0; i < offSize; ++i) {
                    rawDelta |= static_cast<uint64_t>(runPtr[pos++]) << (i * 8);
                }
                if (offSize < 8 && (runPtr[pos - 1] & 0x80)) {
                    rawDelta |= (~0ULL << (offSize * 8));
                }
                currentLcn += static_cast<int64_t>(rawDelta);
                runs.push_back({ currentLcn, clusterCount });
            } else {
                runs.push_back({ -1, clusterCount });
            }
        }
        return runs;
    }

    bool ReadMftExtents(std::vector<DataRun>& outRuns) {
        uint32_t recSize = volData_.BytesPerFileRecordSegment;
        uint32_t readSize = std::max(recSize, static_cast<uint32_t>(volData_.BytesPerSector));
        std::vector<uint8_t> sectorBuf(readSize);

        LARGE_INTEGER offset{};
        offset.QuadPart = volData_.MftStartLcn.QuadPart * volData_.BytesPerCluster;
        if (!SetFilePointerEx(volumeHandle_, offset, nullptr, FILE_BEGIN)) return false;

        DWORD bytesRead = 0;
        if (!ReadFile(volumeHandle_, sectorBuf.data(), readSize, &bytesRead, nullptr) || bytesRead < recSize) {
            return false;
        }
        if (!ApplyUsaFixup(sectorBuf.data(), recSize)) return false;

        auto* hdr = reinterpret_cast<MftRecordHeader*>(sectorBuf.data());
        uint32_t attrOff = hdr->firstAttributeOffset;
        while (attrOff + 16U <= recSize) {
            auto* attr = reinterpret_cast<NtfsAttrHeader*>(sectorBuf.data() + attrOff);
            if (attr->type == kAttrEnd || attr->length == 0 || attrOff + attr->length > recSize) break;
            if (attr->type == kAttrData && attr->nameLength == 0 && attr->nonResident == 1) {
                uint32_t runsOff = attr->nonResidentData.dataRunsOffset;
                if (runsOff < attr->length) {
                    outRuns = ParseDataRuns(sectorBuf.data() + attrOff + runsOff, attr->length - runsOff);
                    return !outRuns.empty();
                }
            }
            attrOff += attr->length;
        }
        return false;
    }

    bool ScanRawMft() {
        std::vector<DataRun> mftRuns;
        if (!ReadMftExtents(mftRuns)) return false;

        uint32_t recSize = volData_.BytesPerFileRecordSegment;
        uint32_t clusterSize = volData_.BytesPerCluster;
        uint64_t totalRecords = static_cast<uint64_t>(volData_.MftValidDataLength.QuadPart) / recSize;
        if (totalRecords > kMaxSanityMftIndex) return false;

        nodes_.clear();
        nodes_.resize(static_cast<size_t>(totalRecords) + 1024);

        constexpr uint64_t kChunkBytes = 4ULL * 1024 * 1024;
        std::vector<uint8_t> buffer(static_cast<size_t>(kChunkBytes));

        uint64_t currentRecordIndex = 0;
        for (const auto& run : mftRuns) {
            uint64_t runBytes = run.clusterCount * clusterSize;
            if (run.lcn < 0) {
                currentRecordIndex += runBytes / recSize;
                continue;
            }

            LARGE_INTEGER diskOffset{};
            diskOffset.QuadPart = run.lcn * static_cast<int64_t>(clusterSize);
            if (!SetFilePointerEx(volumeHandle_, diskOffset, nullptr, FILE_BEGIN)) continue;

            uint64_t remaining = runBytes;
            while (remaining > 0 && currentRecordIndex < totalRecords) {
                DWORD toRead = static_cast<DWORD>(std::min<uint64_t>(remaining, kChunkBytes));
                DWORD bytesRead = 0;
                if (!ReadFile(volumeHandle_, buffer.data(), toRead, &bytesRead, nullptr) || bytesRead == 0) break;

                uint32_t numRecs = bytesRead / recSize;
                for (uint32_t i = 0; i < numRecs && currentRecordIndex < totalRecords; ++i, ++currentRecordIndex) {
                    ParseSingleMftRecord(buffer.data() + static_cast<size_t>(i) * recSize, recSize, currentRecordIndex);
                }
                remaining -= bytesRead;
            }
        }
        return true;
    }

    void ParseSingleMftRecord(uint8_t* record, uint32_t recSize, uint64_t recordIndex) {
        auto* hdr = reinterpret_cast<MftRecordHeader*>(record);
        if ((hdr->flags & kMftFlagInUse) == 0) return;
        if (!ApplyUsaFixup(record, recSize)) return;

        uint64_t baseIdx = hdr->baseFileRecordSegment & kFrnIndexMask;
        bool isExtension = (baseIdx != 0);
        uint64_t targetIdx = isExtension ? baseIdx : recordIndex;
        if (targetIdx >= nodes_.size()) return;

        FsNode& node = nodes_[targetIdx];
        if (!isExtension) {
            node.inUse = true;
            node.isDirectory = (hdr->flags & kMftFlagDirectory) != 0;
        }

        uint32_t attrOff = hdr->firstAttributeOffset;
        while (attrOff + 16U <= recSize) {
            auto* attr = reinterpret_cast<NtfsAttrHeader*>(record + attrOff);
            if (attr->type == kAttrEnd || attr->length == 0 || attrOff + attr->length > recSize) break;

            if (!isExtension && attr->type == kAttrStandardInfo && attr->nonResident == 0) {
                uint32_t valOff = attr->resident.valueOffset;
                uint32_t valLen = attr->resident.valueLength;
                if (valOff + sizeof(NtfsStandardInfoAttr) <= attr->length && valLen >= sizeof(NtfsStandardInfoAttr)) {
                    auto* si = reinterpret_cast<NtfsStandardInfoAttr*>(record + attrOff + valOff);
                    if (si->fileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) node.isReparse = true;
                }
            } else if (!isExtension && attr->type == kAttrFileName && attr->nonResident == 0) {
                uint32_t valOff = attr->resident.valueOffset;
                uint32_t valLen = attr->resident.valueLength;
                constexpr uint32_t kMinFnSize = static_cast<uint32_t>(offsetof(NtfsFileNameAttr, name));
                if (valOff + kMinFnSize <= attr->length && valLen >= kMinFnSize) {
                    auto* fn = reinterpret_cast<NtfsFileNameAttr*>(record + attrOff + valOff);
                    bool shouldReplace = node.name.empty() || (node.nameNamespace == 2 && fn->nameNamespace != 2);
                    if (shouldReplace && fn->nameLength > 0) {
                        size_t maxChars = (attr->length - valOff - kMinFnSize) / sizeof(wchar_t);
                        size_t len = std::min<size_t>(fn->nameLength, maxChars);
                        node.name.assign(fn->name, len);
                        node.parentIndex = fn->parentDirectory & kFrnIndexMask;
                        node.nameNamespace = fn->nameNamespace;
                        if (fn->flags & FILE_ATTRIBUTE_REPARSE_POINT) node.isReparse = true;
                    }
                }
            } else if (attr->type == kAttrData && attr->nameLength == 0 && !node.isDirectory) {
                if (attr->nonResident == 0) {
                    node.selfSize = attr->resident.valueLength;
                } else if (attr->length >= kMinNonResDataHdrLen && attr->nonResidentData.lowestVcn == 0) {
                    node.selfSize = attr->nonResidentData.dataSize;
                }
            }
            attrOff += attr->length;
        }
    }

    void BuildHierarchyAndAggregate() {
        if (kNtfsRootDirIndex < nodes_.size()) {
            nodes_[kNtfsRootDirIndex].inUse = true;
            nodes_[kNtfsRootDirIndex].isDirectory = true;
            nodes_[kNtfsRootDirIndex].parentIndex = kNtfsRootDirIndex;
            nodes_[kNtfsRootDirIndex].name = std::wstring(1, driveLetter_) + L":";
        }

        for (uint64_t i = 0; i < nodes_.size(); ++i) {
            if (!nodes_[i].inUse || i == kNtfsRootDirIndex || i < 16) continue;
            uint64_t p = nodes_[i].parentIndex;
            if (p < nodes_.size() && nodes_[p].inUse && p != i) {
                nodes_[p].children.push_back(i);
            }
        }

        std::vector<uint64_t> order;
        order.reserve(nodes_.size() / 2);
        std::vector<uint8_t> visited(nodes_.size(), 0);
        std::vector<uint64_t> stack;
        if (kNtfsRootDirIndex < nodes_.size()) {
            visited[kNtfsRootDirIndex] = 1;
            stack.push_back(kNtfsRootDirIndex);
        }

        while (!stack.empty()) {
            uint64_t u = stack.back();
            stack.pop_back();
            order.push_back(u);
            if (!nodes_[u].isReparse) {
                for (uint64_t v : nodes_[u].children) {
                    if (v < nodes_.size() && !visited[v]) {
                        visited[v] = 1;
                        stack.push_back(v);
                    }
                }
            }
        }

        for (auto it = order.rbegin(); it != order.rend(); ++it) {
            FsNode& node = nodes_[*it];
            if (!node.isDirectory) {
                node.totalSize = node.selfSize;
            } else {
                uint64_t sum = 0;
                if (!node.isReparse) {
                    for (uint64_t v : node.children) sum += nodes_[v].totalSize;
                }
                node.totalSize = sum;
            }
        }
    }

    void QueryUsnJournalState() {
        DWORD bytesReturned = 0;
        if (DeviceIoControl(
                volumeHandle_, FSCTL_QUERY_USN_JOURNAL,
                nullptr, 0, &usnJournalData_, sizeof(usnJournalData_),
                &bytesReturned, nullptr)) {
            usnAvailable_ = true;
            nextUsn_ = usnJournalData_.NextUsn;
        }
    }

    bool QuerySingleFileSizeByFrn(uint64_t fullFrn, uint64_t& outSize) const {
        FILE_ID_DESCRIPTOR fid{};
        fid.dwSize = sizeof(fid);
        fid.Type = FileIdType;
        fid.FileId.QuadPart = static_cast<LONGLONG>(fullFrn);

        HANDLE hFile = OpenFileById(
            volumeHandle_, &fid, FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT
        );
        if (hFile == INVALID_HANDLE_VALUE) return false;

        FILE_BASIC_INFO basicInfo{};
        if (GetFileInformationByHandleEx(hFile, FileBasicInfo, &basicInfo, sizeof(basicInfo))) {
            if (basicInfo.FileAttributes & FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS) {
                CloseHandle(hFile);
                return false;
            }
        }

        FILE_STANDARD_INFO stdInfo{};
        bool ok = GetFileInformationByHandleEx(hFile, FileStandardInfo, &stdInfo, sizeof(stdInfo)) != FALSE;
        if (ok) outSize = static_cast<uint64_t>(stdInfo.EndOfFile.QuadPart);
        CloseHandle(hFile);
        return ok;
    }

    void PropagateSizeDeltaLocked(uint64_t startParentIdx, int64_t delta) {
        if (delta == 0) return;
        uint64_t curr = startParentIdx;
        int guard = 0;
        while (curr < nodes_.size() && nodes_[curr].inUse && guard++ < 512) {
            int64_t updated = static_cast<int64_t>(nodes_[curr].totalSize) + delta;
            nodes_[curr].totalSize = updated > 0 ? static_cast<uint64_t>(updated) : 0;
            if (curr == kNtfsRootDirIndex || nodes_[curr].parentIndex == curr) break;
            curr = nodes_[curr].parentIndex;
        }
    }

    void RemoveChildLinkLocked(uint64_t parentIdx, uint64_t childIdx) {
        if (parentIdx >= nodes_.size()) return;
        auto& vec = nodes_[parentIdx].children;
        vec.erase(std::remove(vec.begin(), vec.end(), childIdx), vec.end());
    }

    void AddChildLinkLocked(uint64_t parentIdx, uint64_t childIdx) {
        if (parentIdx >= nodes_.size() || parentIdx == childIdx) return;
        auto& vec = nodes_[parentIdx].children;
        if (std::find(vec.begin(), vec.end(), childIdx) == vec.end()) vec.push_back(childIdx);
    }

    void ApplyUsnRecord(const USN_RECORD_V2* rec) {
        uint64_t idx = rec->FileReferenceNumber & kFrnIndexMask;
        uint64_t parentIdx = rec->ParentFileReferenceNumber & kFrnIndexMask;
        if (idx < 16 || idx >= kMaxSanityMftIndex || parentIdx >= kMaxSanityMftIndex) return;

        bool isDir = (rec->FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        DWORD reason = rec->Reason;
        std::wstring fileName(
            reinterpret_cast<const wchar_t*>(reinterpret_cast<const uint8_t*>(rec) + rec->FileNameOffset),
            rec->FileNameLength / sizeof(wchar_t)
        );

        bool hasNewSize = false;
        uint64_t queriedSize = 0;
        if (!isDir && !(reason & USN_REASON_FILE_DELETE) &&
            (reason & (USN_REASON_DATA_EXTEND | USN_REASON_DATA_TRUNCATION |
                       USN_REASON_DATA_OVERWRITE | USN_REASON_CLOSE))) {
            hasNewSize = QuerySingleFileSizeByFrn(rec->FileReferenceNumber, queriedSize);
        }

        std::unique_lock lock(rwLock_);
        uint64_t maxIdx = std::max(idx, parentIdx);
        if (maxIdx >= nodes_.size()) nodes_.resize(static_cast<size_t>(maxIdx) + 4096);

        FsNode& node = nodes_[idx];
        if (reason & USN_REASON_FILE_DELETE) {
            if (node.inUse) {
                PropagateSizeDeltaLocked(node.parentIndex, -static_cast<int64_t>(node.totalSize));
                RemoveChildLinkLocked(node.parentIndex, idx);
                node = FsNode{};
            }
            return;
        }

        if (!node.inUse && (reason & (USN_REASON_FILE_CREATE | USN_REASON_RENAME_NEW_NAME | USN_REASON_CLOSE))) {
            node.inUse = true;
            node.isDirectory = isDir;
            node.isReparse = (rec->FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
            node.parentIndex = parentIdx;
            node.name = fileName;
            AddChildLinkLocked(parentIdx, idx);
        }

        if (reason & USN_REASON_RENAME_NEW_NAME) {
            node.name = fileName;
            if (node.parentIndex != parentIdx) {
                uint64_t oldParent = node.parentIndex;
                int64_t movedSize = static_cast<int64_t>(node.totalSize);
                PropagateSizeDeltaLocked(oldParent, -movedSize);
                RemoveChildLinkLocked(oldParent, idx);
                node.parentIndex = parentIdx;
                AddChildLinkLocked(parentIdx, idx);
                PropagateSizeDeltaLocked(parentIdx, movedSize);
            }
        }

        if (hasNewSize) {
            int64_t delta = static_cast<int64_t>(queriedSize) - static_cast<int64_t>(node.selfSize);
            if (delta != 0) {
                node.selfSize = queriedSize;
                node.totalSize = queriedSize;
                PropagateSizeDeltaLocked(node.parentIndex, delta);
            }
        }
    }

    void UsnWatcherLoop() {
        READ_USN_JOURNAL_DATA_V0 readData{};
        readData.StartUsn = nextUsn_;
        readData.ReasonMask =
            USN_REASON_FILE_CREATE | USN_REASON_FILE_DELETE |
            USN_REASON_DATA_EXTEND | USN_REASON_DATA_TRUNCATION |
            USN_REASON_DATA_OVERWRITE | USN_REASON_RENAME_NEW_NAME |
            USN_REASON_CLOSE;
        readData.ReturnOnlyOnClose = TRUE;
        readData.Timeout = 0;
        readData.BytesToWaitFor = 1;
        readData.UsnJournalID = usnJournalData_.UsnJournalID;

        HANDLE ioEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (ioEvent == nullptr) return;

        std::vector<uint8_t> buf(64 * 1024);
        HANDLE waitHandles[2] = { stopEvent_, ioEvent };

        while (watcherRunning_.load()) {
            ResetEvent(ioEvent);
            OVERLAPPED ov{};
            ov.hEvent = ioEvent;

            DWORD bytesReturned = 0;
            BOOL ok = DeviceIoControl(
                usnHandle_, FSCTL_READ_USN_JOURNAL,
                &readData, sizeof(readData),
                buf.data(), static_cast<DWORD>(buf.size()),
                &bytesReturned, &ov
            );

            if (!ok) {
                if (GetLastError() == ERROR_IO_PENDING) {
                    DWORD waitRes = WaitForMultipleObjects(2, waitHandles, FALSE, INFINITE);
                    if (waitRes == WAIT_OBJECT_0) {
                        CancelIoEx(usnHandle_, &ov);
                        DWORD ignored = 0;
                        GetOverlappedResult(usnHandle_, &ov, &ignored, TRUE);
                        break;
                    }
                    if (!GetOverlappedResult(usnHandle_, &ov, &bytesReturned, FALSE)) {
                        if (!watcherRunning_.load()) break;
                        std::this_thread::sleep_for(std::chrono::milliseconds(500));
                        continue;
                    }
                } else {
                    if (!watcherRunning_.load()) break;
                    std::this_thread::sleep_for(std::chrono::milliseconds(500));
                    continue;
                }
            }

            if (bytesReturned <= sizeof(USN)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
                continue;
            }

            readData.StartUsn = *reinterpret_cast<USN*>(buf.data());
            DWORD offset = sizeof(USN);
            while (offset + sizeof(USN_RECORD_V2) <= bytesReturned) {
                auto* rec = reinterpret_cast<USN_RECORD_V2*>(buf.data() + offset);
                if (rec->RecordLength == 0 || offset + rec->RecordLength > bytesReturned) break;
                if (rec->MajorVersion == 2) ApplyUsnRecord(rec);
                offset += rec->RecordLength;
            }
        }
        CloseHandle(ioEvent);
    }

    uint64_t ResolvePathLocked(std::wstring path) const {
        if (path.empty()) return kNtfsRootDirIndex;
        while (!path.empty() && (path.front() == L'"' || path.front() == L' ')) path.erase(path.begin());
        while (!path.empty() && (path.back() == L'"' || path.back() == L' ')) path.pop_back();

        std::replace(path.begin(), path.end(), L'/', L'\\');
        if (path.size() >= 2 && path[1] == L':') {
            if (std::towupper(path[0]) != driveLetter_) return UINT64_MAX;
            path = path.substr(2);
        }

        uint64_t curr = kNtfsRootDirIndex;
        size_t pos = 0;
        while (pos < path.size()) {
            while (pos < path.size() && path[pos] == L'\\') ++pos;
            if (pos >= path.size()) break;
            size_t nextSlash = path.find(L'\\', pos);
            std::wstring segment = ToLower(path.substr(pos, nextSlash - pos));
            pos = (nextSlash == std::wstring::npos) ? path.size() : nextSlash + 1;

            bool found = false;
            for (uint64_t childIdx : nodes_[curr].children) {
                if (childIdx < nodes_.size() && nodes_[childIdx].inUse &&
                    ToLower(nodes_[childIdx].name) == segment) {
                    curr = childIdx;
                    found = true;
                    break;
                }
            }
            if (!found) return UINT64_MAX;
        }
        return curr;
    }

    wchar_t                 driveLetter_;
    HANDLE                  volumeHandle_ = INVALID_HANDLE_VALUE;
    HANDLE                  usnHandle_    = INVALID_HANDLE_VALUE;
    HANDLE                  stopEvent_    = nullptr;
    NTFS_VOLUME_DATA_BUFFER volData_{};
    USN_JOURNAL_DATA_V0     usnJournalData_{};
    USN                     nextUsn_      = 0;
    bool                    usnAvailable_ = false;
    std::atomic<bool>       ready_{ false };

    mutable std::shared_mutex rwLock_;
    std::vector<FsNode>       nodes_;

    std::atomic<bool>       watcherRunning_{ false };
    std::thread             watcherThread_;
};

} // namespace fsbar::engine
