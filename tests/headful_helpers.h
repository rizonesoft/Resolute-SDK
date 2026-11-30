// Shared child-process job containment and stand-down helpers for headful tests.
// D00 T01 §3 (extracted from ui_headful_test.cpp so SDK and consumer headful
// cases share one Job Object and stand-down implementation).

#pragma once

#include "fence.h"
#include "ui_host.h"

#include <windows.h>

#include <string>
#include <vector>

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

// Starts `cmd` suspended and ATOMICALLY assigned to CaseJob() inside the
// kernel via PROC_THREAD_ATTRIBUTE_JOB_LIST (Win8+), eliminating any orphan
// window between CreateProcessW and AssignProcessToJobObject.
inline bool StartInJob(std::wstring cmd, const STARTUPINFOW& si, PROCESS_INFORMATION& pi) {
    HANDLE job = CaseJob();
    if (!job) return false;

    SIZE_T attrSize = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attrSize);
    if (attrSize == 0) return false;

    std::vector<unsigned char> attrBuf(attrSize);
    auto*                      attrList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrBuf.data());
    if (!InitializeProcThreadAttributeList(attrList, 1, 0, &attrSize)) return false;

    HANDLE jobs[1] = {job};
    struct AttrListGuard {
        LPPROC_THREAD_ATTRIBUTE_LIST list;
        ~AttrListGuard() { DeleteProcThreadAttributeList(list); }
    } attrGuard{attrList};

    // PROC_THREAD_ATTRIBUTE_JOB_LIST = ProcThreadAttributeValue(13, FALSE, TRUE, FALSE) = 0x0002000D.
    constexpr DWORD_PTR kJobListAttr = 0x0002000Du;
    if (!UpdateProcThreadAttribute(attrList, 0, kJobListAttr, static_cast<void*>(jobs), sizeof(jobs), nullptr, nullptr))
        return false;

    STARTUPINFOEXW siex{};
    siex.StartupInfo    = si;
    siex.StartupInfo.cb = sizeof(STARTUPINFOEXW);
    siex.lpAttributeList = attrList;

    return CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE,
                          CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr, &siex.StartupInfo, &pi) !=
           FALSE;
}

}  // namespace headful
