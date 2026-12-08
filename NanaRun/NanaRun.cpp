/*
 * PROJECT:    NanaRun
 * FILE:       NanaRun.cpp
 * PURPOSE:    Implementation for NanaRun
 *
 * LICENSE:    The MIT License
 *
 * MAINTAINER: MouriNaruto (Kenji.Mouri@outlook.com)
 */

#include <cstdint>
#include <cwchar>
#include <string>
#include <vector>

enum class AccessTokenSourceType : std::int32_t
{
    CurrentProcess = 0,
    Process = 1,
    System = 2,
    CurrentSession = 3,
    Session = 4,
    Service = 5,
    User = 6,
};

enum class MandatoryLabelType : std::int32_t
{
    Default = 0,
    Untrusted = 1,
    Low = 2,
    Medium = 3,
    MediumPlus = 4,
    High = 5,
    System = 6,
    ProtectedProcess = 7,
};

enum class ProcessPriorityType : std::int32_t
{
    Default = 0,
    Idle = 1,
    BelowNormal = 2,
    Normal = 3,
    AboveNormal = 4,
    High = 5,
    RealTime = 6,
};

enum class ShowWindowModeType : std::int32_t
{
    Default = 0,
    Show = 1,
    Hide = 2,
    Maximize = 3,
    Minimize = 4
};

struct EnvironmentConfiguration
{
    AccessTokenSourceType AccessTokenSource =
        AccessTokenSourceType::CurrentProcess;
    std::uint32_t Process = 0;
    std::uint32_t Session = 0;
    std::string ServiceName;
    std::string UserName;
    std::string UserPassword;

    bool UseLinkedAccessToken = false;
    bool UseLuaAccessToken = false;

    bool EnableAllPrivileges = false;
    bool RemoveAllPrivileges = false;
    std::vector<std::string> ExcludedPrivileges;
    std::vector<std::string> IncludedPrivileges;

    MandatoryLabelType IntegrityLevel = MandatoryLabelType::Default;

    bool InheritEnvironmentVariables = true;
    std::vector<std::pair<std::string, std::string>> EnvironmentVariables;

    ProcessPriorityType ProcessPriority = ProcessPriorityType::Default;

    ShowWindowModeType ShowWindowMode = ShowWindowModeType::Default;

    bool WaitForExit = false;

    std::string CurrentDirectory;

    bool UseCurrentConsole = false;
};

////////////////////////////////////////////////////////////////////////////////

#include <Windows.h>

int main()
{
    DWORD LastError = ERROR_SUCCESS;

    HANDLE SandboxTokenHandle = nullptr;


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
            &SandboxTokenHandle))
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
                    SandboxTokenHandle,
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

    if (ERROR_SUCCESS == LastError)
    {
        STARTUPINFOW StartupInfo = {};
        StartupInfo.cb = sizeof(STARTUPINFOW);

        PROCESS_INFORMATION ProcessInformation = {};

        std::wstring CommandLine = L"cmd.exe";

        if (::CreateProcessAsUserW(
            SandboxTokenHandle,
            nullptr,
            CommandLine.data(),
            nullptr,
            nullptr,
            FALSE,
            CREATE_UNICODE_ENVIRONMENT,
            nullptr,
            nullptr,
            &StartupInfo,
            &ProcessInformation))
        {
            ::WaitForSingleObjectEx(
                ProcessInformation.hProcess,
                INFINITE,
                FALSE);

            ::CloseHandle(ProcessInformation.hThread);
            ::CloseHandle(ProcessInformation.hProcess);
        }
        else
        {
            LastError = ::GetLastError();
        }
    }

    std::wprintf(L"Hello World! - NanaRun (Console)");

    std::getchar();

    return 0;
}
