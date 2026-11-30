// Suite-level teardown for the fixture store. D00 T02 §2, concurrency-safe by D00 T01 §3.
//
// Coordinates across concurrent ctest processes (for example `ctest -j 4` or
// simultaneous Debug and Release runs) with an OS-released LockFileEx lock:
//   - At run start, if a non-blocking exclusive lock succeeds, no other test
//     process holds live fixtures (any residue is from a crashed run), so both
//     roots are swept before downgrading to a shared lock.
//   - If another test process already holds the lock, sweeping is skipped and
//     this process takes a blocking shared lock (waiting if a sweep is in
//     progress) so it never deletes another live process's fixtures.
//   - At run end, empty roots are removed and the lock handle is closed.

#include <catch2/reporters/catch_reporter_event_listener.hpp>
#include <catch2/reporters/catch_reporter_registrars.hpp>

#include "fixtures.h"

#include <windows.h>

#include <filesystem>

namespace {

class FixtureStoreTeardown : public Catch::EventListenerBase {
public:
    using Catch::EventListenerBase::EventListenerBase;

    void testRunStarting(const Catch::TestRunInfo&) override {
        const auto lockPath = std::filesystem::temp_directory_path() / L"resolute-test-fixtures-sweep.lock";
        m_lockFile = CreateFileW(lockPath.c_str(), GENERIC_READ | GENERIC_WRITE,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                                 FILE_ATTRIBUTE_NORMAL, nullptr);
        if (m_lockFile == INVALID_HANDLE_VALUE) {
            // Fall back to safe non-destructive behavior if lock creation fails.
            return;
        }

        OVERLAPPED ov{};
        if (LockFileEx(m_lockFile, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &ov)) {
            try {
                resolute::fixtures::RegistryFixture::SweepRoot();
                resolute::fixtures::FileTreeFixture::SweepStoreRoot();
            } catch (...) {
                UnlockFileEx(m_lockFile, 0, 1, 0, &ov);
                CloseHandle(m_lockFile);
                m_lockFile = INVALID_HANDLE_VALUE;
                throw;
            }
            UnlockFileEx(m_lockFile, 0, 1, 0, &ov);
        }

        // Hold a shared lock for the remainder of this run (blocks until any
        // in-progress exclusive sweep finishes, and prevents later processes
        // from sweeping while this run is active).
        OVERLAPPED sharedOv{};
        if (LockFileEx(m_lockFile, 0, 0, 1, 0, &sharedOv)) {
            m_sharedLocked = true;
        }
    }

    void testRunEnded(const Catch::TestRunStats&) override {
        if (m_lockFile != INVALID_HANDLE_VALUE) {
            if (m_sharedLocked) {
                OVERLAPPED ov{};
                UnlockFileEx(m_lockFile, 0, 1, 0, &ov);
                m_sharedLocked = false;
            }
            OVERLAPPED endOv{};
            if (LockFileEx(m_lockFile, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &endOv)) {
                resolute::fixtures::RegistryFixture::RemoveRootIfEmpty();
                resolute::fixtures::FileTreeFixture::RemoveStoreRootIfEmpty();
                UnlockFileEx(m_lockFile, 0, 1, 0, &endOv);
            }
            CloseHandle(m_lockFile);
            m_lockFile = INVALID_HANDLE_VALUE;
        }
    }

private:
    HANDLE m_lockFile     = INVALID_HANDLE_VALUE;
    bool   m_sharedLocked = false;
};

}  // namespace

// NOLINTNEXTLINE(bugprone-throwing-static-initialization)
CATCH_REGISTER_LISTENER(FixtureStoreTeardown)
