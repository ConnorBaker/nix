#include "nix/util/thread-pool.hh"
#include "nix/util/util.hh"
#include "nix/util/bump-memory-resource.hh"
#include "nix/util/file-system.hh"
#include "nix/util/strings.hh"
#include "nix/util/system-error.hh"

#include <gtest/gtest.h>

#include <cinttypes>
#include <cstdio>
#include <memory_resource>
#include <numeric>
#include <optional>

#ifdef __linux__
#  include <sys/mman.h>
#  include <unistd.h>
#endif

namespace nix {

#ifdef __linux__
/**
 * The `VmFlags` that /proc/self/smaps shows for the mapping that contains
 * `p`, or nothing if that mapping has no `VmFlags` line. `hg` among them
 * records MADV_HUGEPAGE advice, whether or not huge pages back the mapping.
 */
static std::optional<StringSet> vmFlagsAt(const void * p)
{
    auto addr = reinterpret_cast<std::uintptr_t>(p);
    bool inMapping = false;
    for (auto & line : tokenizeString<std::vector<std::string>>(readFile("/proc/self/smaps"), "\n")) {
        std::uintptr_t start, end;
        if (std::sscanf(line.c_str(), "%" SCNxPTR "-%" SCNxPTR " ", &start, &end) == 2) {
            if (inMapping)
                return std::nullopt;
            inMapping = start <= addr && addr < end;
        } else if (inMapping && line.starts_with("VmFlags:"))
            return tokenizeString<StringSet>(line.substr(8), " ");
    }
    return std::nullopt;
}

/**
 * Whether MADV_HUGEPAGE sets `hg` on a probe mapping. Linux without
 * transparent huge page support and qemu-user reject the advice or do not
 * record it, and kernels before 3.8 show no `VmFlags`; where it is not
 * recorded, its absence from a region says nothing.
 */
static bool hugePageAdviceRecorded()
{
#  ifdef MADV_HUGEPAGE
    auto size = static_cast<std::size_t>(::sysconf(_SC_PAGESIZE));
    void * p = ::mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED)
        throw SysError("mmap");
    ::madvise(p, size, MADV_HUGEPAGE);
    auto flags = vmFlagsAt(p);
    ::munmap(p, size);
    return flags && flags->contains("hg");
#  else
    return false;
#  endif
}

/* The region must not be advised with MADV_HUGEPAGE. Where
   transparent_hugepage/defrag is `madvise`, the kernel's default, a fault in
   an advised range that finds no free 2 MiB block compacts and reclaims
   memory synchronously, and an evaluation faults in a new 2 MiB extent of the
   region again and again. */
TEST(BumpMemoryResource, DoesNotAdviseHugePages)
{
    if (!hugePageAdviceRecorded())
        GTEST_SKIP() << "MADV_HUGEPAGE is not recorded in VmFlags here";
    BumpMemoryResource resource;
    auto * first = static_cast<char *>(resource.allocate(4096));
    if (resource.allocate(4096) != first + 4096)
        GTEST_SKIP() << "the resource reserved no region; its allocations come from its upstream resource";
    auto flags = vmFlagsAt(first);
    ASSERT_TRUE(flags) << "the region's mapping has no VmFlags line";
    EXPECT_FALSE(flags->contains("hg"));
}
#endif

TEST(BumpMemoryResource, ConcurrentAllocation)
{
    static constexpr unsigned numThreads = 8;
    std::pmr::synchronized_pool_resource fallbackResource;
    BumpMemoryResource resource{BumpMemoryResource::defaultReserveSize, &fallbackResource};
    std::pmr::polymorphic_allocator alloc{&resource};

    ThreadPool pool(numThreads);
    // Use std::optional to make sure our allocator is used.
    std::array<std::optional<std::pmr::vector<std::optional<std::pmr::vector<int>>>>, numThreads> vectors;

    static constexpr std::size_t intVecSize = 511;
    static constexpr std::size_t numIters = 311;

    for (auto && [i, vec] : enumerate(vectors)) {
        pool.enqueue([i, &alloc, &vec]() {
            vec = std::pmr::vector<std::optional<std::pmr::vector<int>>>(alloc);
            for (unsigned j = 0; j < numIters; ++j) {
                vec->push_back(std::pmr::vector<int>(alloc));
                auto & iotaVec = vec->back();
                iotaVec->resize(intVecSize);
                std::iota(iotaVec->begin(), iotaVec->end(), i + j);
            }
        });
    }

    pool.process();

    for (auto && [i, vec] : enumerate(vectors)) {
        ASSERT_EQ(vec->size(), numIters);
        for (const auto & [j, intVec] : enumerate(*vec))
            ASSERT_TRUE(std::ranges::equal(*intVec, std::views::iota(i + j, i + j + intVecSize)));
    }
}

} // namespace nix
