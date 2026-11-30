// Shared child-process job containment and stand-down helpers for headful tests.
// D00 T01 §3 (extracted from ui_headful_test.cpp so SDK and consumer headful
// cases share one Job Object and stand-down implementation).

#pragma once

#include "fence.h"
#include "ui_host.h"

#include <windows.h>

#include <string>

namespace headful {

// Waits up to `ms` for `done`, pumping messages, and gives up early when the
// operator returns to a collecting run: the caller then stands down.
template <class Done>
bool WaitOrStandDown(Done done, DWORD ms) {
    const ULONGLONG end = GetTickCount64() + ms;
    while (!done()) {
        if (fence::InputResumed() || GetTickCount64() > end) return false;
        uitest::PumpFor(25);
    }
    return !fence::InputResumed();
}

// A child process a case started: ended when the case ends, however it ends.
struct Child {
    PROCESS_INFORMATION pi{};
    ~Child() {
        if (!pi.hProcess) return;
        if (WaitForSingleObject(pi.hProcess, 0) == WAIT_TIMEOUT) TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, 5000);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    Child()                        = default;
    Child(const Child&)            = delete;
    Child& operator=(const Child&) = delete;
};

// A kill-on-close Job Object every child process joins: its handle closes when
// the test process exits (even if ctest kills it on timeout), so no launched
// process outlives the case that started it.
inline HANDLE CaseJob() {
    static HANDLE job = [] {
        HANDLE j = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (j && !SetInformationJobObject(j, JobObjectExtendedLimitInformation, &limits, sizeof(limits))) {
            CloseHandle(j);
            j = nullptr;
        }
        return j;
    }();
    return job;
}

// Starts `cmd` suspended inside CaseJob(); the caller adopts and resumes it.
inline bool StartInJob(std::wstring cmd, const STARTUPINFOW& si, PROCESS_INFORMATION& pi) {
    STARTUPINFOW copy = si;
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED, nullptr, nullptr, &copy, &pi))
        return false;
    HANDLE job = CaseJob();
    if (!job || !AssignProcessToJobObject(job, pi.hProcess)) {
        TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, 5000);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        pi = {};
        return false;
    }
    return true;
}

}  // namespace headful
