/*
 * PROJECT:    NanaRun
 * FILE:       TinyBox.cpp
 * PURPOSE:    Implementation for TinyBox
 *
 * LICENSE:    The MIT License
 *
 * MAINTAINER: MouriNaruto (Kenji.Mouri@outlook.com)
 */

#include <Mile.Helpers.CppBase.h>

#include <map>
#include <string>
#include <vector>

#include <cstring>
#include <cwchar>
#include <stdexcept>

#include <Windows.h>

#include <UserEnv.h>
#pragma comment(lib, "UserEnv.lib")

#include <AclAPI.h>
#include <sddl.h>

#pragma comment(lib, "Advapi32.lib")

#include <Shlwapi.h>
#pragma comment(lib, "Shlwapi.lib")

#include <Mile.Project.Version.h>

namespace
{
    // From the following references:
    // - https://learn.microsoft.com/en-us/windows/win32
    //   /api/winbase/nf-winbase-getenvironmentvariable
    // - https://learn.microsoft.com/en-us/windows/win32
    //   /procthread/changing-environment-variables
    // We will know:
    // - An environment variable has a maximum size limit of 32,767 characters,
    //   including the null-terminating character.
    // - All strings in the environment block must be sorted alphabetically by
    //   name. The sort is case-insensitive, Unicode order, without regard to
    //   locale. Because the equal sign is a separator, it must not be used in
    //   the name of an environment variable.

    struct EnvironmentNameComparer
    {
        bool operator()(
            std::wstring const& Left,
            std::wstring const& Right) const
        {
            return CSTR_LESS_THAN == ::CompareStringOrdinal(
                Left.c_str(),
                static_cast<int>(Left.size()),
                Right.c_str(),
                static_cast<int>(Right.size()),
                TRUE);
        }
    };

    using EnvironmentDictionary =
        std::map<std::wstring, std::wstring, EnvironmentNameComparer>;

    static bool IsValidEnvironmentNameValueLength(
        std::wstring const& String)
    {
        // The 32,767-character limit includes the null terminator.
        // Since std::wstring::size() excludes it, the size must be < 32767.
        return String.size() < 32767;
    }

    static bool IsValidEnvironmentName(
        std::wstring const& Name)
    {
        // Require a nonempty name of valid length without embedded nulls or
        // equal signs. Keep only ordinary environment variable names, excluding
        // DOS-style per-drive current-directory entries such as "=C:".
        return (
            !Name.empty() &&
            ::IsValidEnvironmentNameValueLength(Name) &&
            std::wstring::npos == Name.find(L'\0') &&
            std::wstring::npos == Name.find(L'='));
    }

    static bool IsValidEnvironmentValue(
        std::wstring const& Value)
    {
        // Require a value of valid length without embedded nulls.
        return (
            ::IsValidEnvironmentNameValueLength(Value) &&
            std::wstring::npos == Value.find(L'\0'));
    }

    EnvironmentDictionary FromEnvironment(
        _In_opt_ LPVOID Environment)
    {
        EnvironmentDictionary Result;
        if (Environment)
        {
            for (LPCWSTR Current = static_cast<LPCWSTR>(Environment);
                *Current != L'\0';
                Current += std::wcslen(Current) + 1)
            {
                LPCWSTR Separator = std::wcschr(Current + 1, L'=');
                if (!Separator)
                {
                    // The environment entry has no separator, so it is invalid.
                    // Skip it and continue to the next entry.
                    continue;
                }
                std::wstring Name = std::wstring(Current, Separator);
                std::wstring Value = std::wstring(Separator + 1);
                if (!::IsValidEnvironmentName(Name) ||
                    !::IsValidEnvironmentValue(Value))
                {
                    // The environment variable name or value is invalid, so skip it
                    // and continue to the next variable.
                    continue;
                }
                Result.emplace(Name, Value);
            }
        }
        return Result;
    }

    std::vector<wchar_t> ToEnvironment(
        EnvironmentDictionary const& Environment)
    {
        std::vector<wchar_t> Result;
        for (auto const& Variable : Environment)
        {
            std::wstring const& Name = Variable.first;
            std::wstring const& Value = Variable.second;
            if (!::IsValidEnvironmentName(Name) ||
                !::IsValidEnvironmentValue(Value))
            {
                // The environment variable name or value is invalid, so skip it
                // and continue to the next variable.
                continue;
            }
            Result.insert(Result.end(), Name.begin(), Name.end());
            Result.push_back(L'=');
            Result.insert(Result.end(), Value.begin(), Value.end());
            Result.push_back(L'\0');
        }
        if (Result.empty())
        {
            Result.push_back(L'\0');
        }
        Result.push_back(L'\0');
        return Result;
    }

    EnvironmentDictionary InitializeEnvironmentBlock(
        _In_opt_ HANDLE Token,
        _In_ BOOL Inherit)
    {
        EnvironmentDictionary Result;
        {
            LPVOID Environment = nullptr;
            if (::CreateEnvironmentBlock(&Environment, Token, Inherit))
            {
                Result = ::FromEnvironment(Environment);
                ::DestroyEnvironmentBlock(Environment);
            }
        }
        return Result;
    }

    std::wstring GetAbsolutePath(
        std::wstring const& FileName)
    {
        // 32767 is the maximum path length without the terminating null
        // character.
        std::wstring Path(32767, L'\0');
        Path.resize(::GetFullPathNameW(
            FileName.c_str(),
            static_cast<DWORD>(Path.size()),
            &Path[0],
            nullptr));
        return Path;
    }

    std::wstring GetSystemPath()
    {
        // The system directory path must remain compatible with legacy
        // applications, so MAX_PATH is sufficient. Reserve one character
        // for the null terminator.
        std::wstring Path(MAX_PATH - 1, L'\0');
        Path.resize(::GetSystemDirectoryW(
            &Path[0],
            static_cast<DWORD>(Path.size())));
        return Path;
    }

    DWORD CreateLowIntegritySacl(_Outptr_ PACL* Sacl)
    {
        *Sacl = nullptr;

        SID LowSid = {};
        DWORD SidSize = sizeof(LowSid);

        if (!::CreateWellKnownSid(
            WinLowLabelSid,
            nullptr,
            &LowSid,
            &SidSize))
        {
            return ::GetLastError();
        }

        DWORD AclSize = static_cast<DWORD>(
            sizeof(ACL) +
            FIELD_OFFSET(SYSTEM_MANDATORY_LABEL_ACE, SidStart)) +
            SidSize;

        PACL Result = reinterpret_cast<PACL>(
            ::LocalAlloc(LMEM_FIXED, AclSize));

        if (!Result)
        {
            return ::GetLastError();
        }

        if (!::InitializeAcl(Result, AclSize, ACL_REVISION) ||
            !::AddMandatoryAce(
                Result,
                ACL_REVISION,
                OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE,
                SYSTEM_MANDATORY_LABEL_NO_WRITE_UP,
                &LowSid))
        {
            DWORD Error = ::GetLastError();
            ::LocalFree(Result);
            return Error;
        }

        *Sacl = Result;
        return ERROR_SUCCESS;
    }

    DWORD SetRootDirectoryPermissions(_In_ PCWSTR Root)
    {
        SECURITY_INFORMATION Information =
            DACL_SECURITY_INFORMATION |
            LABEL_SECURITY_INFORMATION;

        ACCESS_MASK Access = 0;
        ::SetSecurityAccessMask(Information, &Access);
        Access |= READ_CONTROL | FILE_READ_ATTRIBUTES;

        HANDLE Directory = ::CreateFileW(
            Root,
            Access,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr,
            OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS,
            nullptr);

        if (Directory == INVALID_HANDLE_VALUE)
        {
            return ::GetLastError();
        }

        DWORD Error = ERROR_SUCCESS;
        PSECURITY_DESCRIPTOR OriginalDescriptor = nullptr;
        PACL NewDacl = nullptr;
        PACL LabelAcl = nullptr;

        do
        {
            PACL OriginalDacl = nullptr;

            Error = ::GetSecurityInfo(
                Directory,
                SE_FILE_OBJECT,
                DACL_SECURITY_INFORMATION,
                nullptr,
                nullptr,
                &OriginalDacl,
                nullptr,
                &OriginalDescriptor);

            if (Error != ERROR_SUCCESS)
            {
                break;
            }

            // Preserve a null DACL, which already grants unrestricted access.
            if (OriginalDacl)
            {
                BYTE AuthenticatedUsersSid[SECURITY_MAX_SID_SIZE] = {};
                DWORD SidSize = sizeof(AuthenticatedUsersSid);

                if (!::CreateWellKnownSid(
                    WinAuthenticatedUserSid,
                    nullptr,
                    AuthenticatedUsersSid,
                    &SidSize))
                {
                    Error = ::GetLastError();
                    break;
                }

                EXPLICIT_ACCESS_W Entry = {};
                Entry.grfAccessPermissions = FILE_ALL_ACCESS;
                Entry.grfAccessMode = GRANT_ACCESS;
                Entry.grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
                Entry.Trustee.TrusteeForm = TRUSTEE_IS_SID;
                Entry.Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP;
                Entry.Trustee.ptstrName =
                    reinterpret_cast<PWSTR>(AuthenticatedUsersSid);

                Error = ::SetEntriesInAclW(
                    1,
                    &Entry,
                    OriginalDacl,
                    &NewDacl);

                if (Error != ERROR_SUCCESS)
                {
                    break;
                }
            }

            Error = ::CreateLowIntegritySacl(&LabelAcl);
            if (Error != ERROR_SUCCESS)
            {
                break;
            }

            // Apply the merged DACL and Low label without changing ownership.
            Error = ::SetSecurityInfo(
                Directory,
                SE_FILE_OBJECT,
                Information,
                nullptr,
                nullptr,
                NewDacl,
                LabelAcl);
        } while (false);

        ::LocalFree(NewDacl);
        ::LocalFree(LabelAcl);
        ::LocalFree(OriginalDescriptor);
        ::CloseHandle(Directory);

        return Error;
    }

    bool PrepareDirectories(
        std::wstring const& FormalizedRootPath)
    {
        if (!::PathFileExistsW(FormalizedRootPath.c_str()))
        {
            if (!::MileCreateDirectory(FormalizedRootPath.c_str()))
            {
                return false;
            }
        }

        DWORD Error = ::SetRootDirectoryPermissions(FormalizedRootPath.c_str());
        if (ERROR_SUCCESS != Error)
        {
            ::SetLastError(Error);
            return false;
        }
        

        LPCWSTR Directories[] =
        {
            L"\\AppData\\Local\\Temp",
            L"\\AppData\\Roaming"
        };
        const std::size_t DirectoryCount =
            sizeof(Directories) / sizeof(*Directories);

        for (std::size_t Index = 0; Index < DirectoryCount; ++Index)
        {
            std::wstring DirectoryPath =
                FormalizedRootPath + Directories[Index];
            if (!::PathFileExistsW(DirectoryPath.c_str()))
            {
                if (!::MileCreateDirectory(DirectoryPath.c_str()))
                {
                    return false;
                }
            }
        }

        return true;
    }

    bool PrepareToken(
        _Out_ PHANDLE TokenHandle)
    {
        if (!TokenHandle)
        {
            return false;
        }
        *TokenHandle = nullptr;

        DWORD LastError = ERROR_SUCCESS;

        HANDLE CurrentProcessTokenHandle = nullptr;
        if (::OpenProcessToken(
            ::GetCurrentProcess(),
            MAXIMUM_ALLOWED,
            &CurrentProcessTokenHandle))
        {
            if (::CreateRestrictedToken(
                CurrentProcessTokenHandle,
                DISABLE_MAX_PRIVILEGE,
                0,
                nullptr,
                0,
                nullptr,
                0,
                nullptr,
                TokenHandle))
            {
                SID_IDENTIFIER_AUTHORITY MandatoryLabelAuthority =
                    SECURITY_MANDATORY_LABEL_AUTHORITY;
                TOKEN_MANDATORY_LABEL MandatoryLabel = {};
                if (::AllocateAndInitializeSid(
                    &MandatoryLabelAuthority,
                    1,
                    SECURITY_MANDATORY_LOW_RID,
                    0,
                    0,
                    0,
                    0,
                    0,
                    0,
                    0,
                    &MandatoryLabel.Label.Sid))
                {
                    MandatoryLabel.Label.Attributes = SE_GROUP_INTEGRITY;
                    if (!::SetTokenInformation(
                        *TokenHandle,
                        TokenIntegrityLevel,
                        &MandatoryLabel,
                        sizeof(TOKEN_MANDATORY_LABEL)))
                    {
                        LastError = ::GetLastError();
                    }

                    ::FreeSid(MandatoryLabel.Label.Sid);
                }
                else
                {
                    LastError = ::GetLastError();
                }
            }
            else
            {
                LastError = ::GetLastError();
            }

            ::CloseHandle(CurrentProcessTokenHandle);
        }
        else
        {
            LastError = ::GetLastError();
        }

        if (LastError != ERROR_SUCCESS)
        {
            if (*TokenHandle)
            {
                ::CloseHandle(*TokenHandle);
                *TokenHandle = nullptr;
            }
            ::SetLastError(LastError);
            return false;
        }

        return true;
    }

    bool PrepareJobObject(
        _Out_ PHANDLE JobObjectHandle)
    {
        if (!JobObjectHandle)
        {
            return false;
        }

        DWORD LastError = ERROR_SUCCESS;

        *JobObjectHandle = ::CreateJobObjectW(nullptr, nullptr);
        if (*JobObjectHandle)
        {
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION ExtendedLimitInformation = {};
            ExtendedLimitInformation.BasicLimitInformation.LimitFlags =
                JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
            if (!::SetInformationJobObject(
                *JobObjectHandle,
                JobObjectExtendedLimitInformation,
                &ExtendedLimitInformation,
                sizeof(ExtendedLimitInformation)))
            {
                LastError = ::GetLastError();
            }
        }
        else
        {
            LastError = ::GetLastError();
        }

        if (LastError != ERROR_SUCCESS)
        {
            if (*JobObjectHandle)
            {
                ::CloseHandle(*JobObjectHandle);
                *JobObjectHandle = nullptr;
            }
            ::SetLastError(LastError);
            return false;
        }

        return true;
    }
}

#include <cstdio>

int main()
{
    ::std::printf(
        "TinyBox " MILE_PROJECT_VERSION_UTF8_STRING " (Build "
        MILE_PROJECT_MACRO_TO_UTF8_STRING(MILE_PROJECT_VERSION_BUILD) ")" "\n"
        "(c) M2-Team and Contributors. All rights reserved.\n"
        "\n");

    auto ConsoleCtrlHandler = [](DWORD CtrlType) -> BOOL
    {
        UNREFERENCED_PARAMETER(CtrlType);
        return TRUE;
    };

    // Allow the child to receive Ctrl+C normally, while preventing Ctrl+C
    // and Ctrl+Break from terminating the host.
    if (!::SetConsoleCtrlHandler(nullptr, FALSE) ||
        !::SetConsoleCtrlHandler(ConsoleCtrlHandler, TRUE))
    {
        return static_cast<int>(::GetLastError());
    }

    std::vector<std::wstring> Arguments =
        Mile::SplitCommandLineWideString(::GetCommandLineW());

    if (Arguments.size() > 2 ||
        (Arguments.size() == 2 && Arguments[1].empty()))
    {
        std::printf(
            "Format: TinyBox [ProfileRoot]\n"
            "\n"
            "Note:\n"
            "  If ProfileRoot is not specified, the \".\\Profiles\\Default\"\n"
            "  directory will be used.\n"
            "\n");
    }

    std::wstring FormalizedRootPath = ::GetAbsolutePath(
        Arguments.size() == 2 ? Arguments[1] : L".\\Profiles\\Default");
    if (FormalizedRootPath.empty())
    {
        return static_cast<int>(::GetLastError());
    }
    if (L'\\' == FormalizedRootPath.back())
    {
        FormalizedRootPath.pop_back();
    }

    if (!::PrepareDirectories(FormalizedRootPath))
    {
        return static_cast<int>(::GetLastError());
    }
    std::printf(
        "TinyBox is ready to run with profile root: %ls\n"
        "\n",
        FormalizedRootPath.c_str());

    HANDLE TokenHandle = nullptr;
    if (!::PrepareToken(&TokenHandle))
    {
        return static_cast<int>(::GetLastError());
    }
    auto TokenHandleCleanup = Mile::ScopeExitTaskHandler([&]()
    {
        if (TokenHandle)
        {
            ::CloseHandle(TokenHandle);
            TokenHandle = nullptr;
        }
    });

    EnvironmentDictionary Environment =
        ::InitializeEnvironmentBlock(TokenHandle, FALSE);
    if (Environment.empty())
    {
        return static_cast<int>(::GetLastError());
    }
    Environment[L"USERPROFILE"] = FormalizedRootPath;
    Environment[L"APPDATA"] =
        Environment[L"USERPROFILE"] + L"\\AppData\\Roaming";
    Environment[L"LOCALAPPDATA"] =
        Environment[L"USERPROFILE"] + L"\\AppData\\Local";
    Environment[L"TEMP"] = Environment[L"LOCALAPPDATA"] + L"\\Temp";
    Environment[L"TMP"] = Environment[L"TEMP"];
    Environment[L"HOMEDRIVE"] = Environment[L"USERPROFILE"].substr(0, 2);
    Environment[L"HOMEPATH"] = Environment[L"USERPROFILE"].substr(2);
    Environment[L"__COMPAT_LAYER"] = L"RunAsInvoker";

    HANDLE JobObjectHandle = nullptr;
    if (!::PrepareJobObject(&JobObjectHandle))
    {
        return static_cast<int>(::GetLastError());
    }
    auto JobObjectHandleCleanup = Mile::ScopeExitTaskHandler([&]()
    {
        if (JobObjectHandle)
        {
            ::CloseHandle(JobObjectHandle);
            JobObjectHandle = nullptr;
        }
    });

    std::wstring CommandLine = Mile::FormatWideString(
        L"\"%s\\cmd.exe\" /d /k",
        ::GetSystemPath().c_str());

    std::wstring StartupScriptPath = FormalizedRootPath + L"\\Startup.cmd";
    if (::PathFileExistsW(StartupScriptPath.c_str()) &&
        !::PathIsDirectoryW(StartupScriptPath.c_str()))
    {
        CommandLine += L" \"" + StartupScriptPath + L"\"";
    }

    STARTUPINFOEXW StartupInfo = {};
    StartupInfo.StartupInfo.cb = sizeof(STARTUPINFOEXW);

    DWORD AttributeCount = 1;
    SIZE_T AttributeListSize = 0;
    ::InitializeProcThreadAttributeList(
        nullptr,
        AttributeCount,
        0,
        &AttributeListSize);

    std::vector<BYTE> AttributeListStorage(AttributeListSize);
    StartupInfo.lpAttributeList =
        reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(
            AttributeListStorage.data());
    if (!::InitializeProcThreadAttributeList(
        StartupInfo.lpAttributeList,
        AttributeCount,
        0,
        &AttributeListSize))
    {
        return static_cast<int>(::GetLastError());
    }
    auto AttributeListCleanup = Mile::ScopeExitTaskHandler([&]()
    {
        if (StartupInfo.lpAttributeList)
        {
            ::DeleteProcThreadAttributeList(StartupInfo.lpAttributeList);
            StartupInfo.lpAttributeList = nullptr;
        }
    });

    if (!::UpdateProcThreadAttribute(
        StartupInfo.lpAttributeList,
        0,
        PROC_THREAD_ATTRIBUTE_JOB_LIST,
        &JobObjectHandle,
        sizeof(JobObjectHandle),
        nullptr,
        nullptr))
    {
        return static_cast<int>(::GetLastError());
    }

    PROCESS_INFORMATION ProcessInformation = {};

    if (!::CreateProcessAsUserW(
        TokenHandle,
        nullptr,
        CommandLine.data(),
        nullptr,
        nullptr,
        FALSE,
        CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT,
        ::ToEnvironment(Environment).data(),
        FormalizedRootPath.c_str(),
        &StartupInfo.StartupInfo,
        &ProcessInformation))
    {
        return static_cast<int>(::GetLastError());
    }
    auto CreateProcessCleanup = Mile::ScopeExitTaskHandler([&]()
    {
        if (ProcessInformation.hThread)
        {
            ::CloseHandle(ProcessInformation.hThread);
            ProcessInformation.hThread = nullptr;
        }
        if (ProcessInformation.hProcess)
        {
            ::CloseHandle(ProcessInformation.hProcess);
            ProcessInformation.hProcess = nullptr;
        }
    });

    ::WaitForSingleObjectEx(ProcessInformation.hProcess, INFINITE, FALSE);

    DWORD ExitCode = 0;
    if (!::GetExitCodeProcess(ProcessInformation.hProcess, &ExitCode))
    {
        return static_cast<int>(::GetLastError());
    }

    return static_cast<int>(ExitCode);
}
