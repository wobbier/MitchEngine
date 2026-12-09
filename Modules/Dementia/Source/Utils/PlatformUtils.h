#pragma once

#include "StringUtils.h"
#include <Path.h>
#include <Core/Buffer.h>
#include <functional>

namespace PlatformUtils
{
    // The process calls (RunProcess, SystemCall, RunCommand, RunDetached, and the file manager and
    // code editor openers) start nothing in a build without ME_PROCESSES (the Lean flavor):
    // RunCommand returns -1 there.
    void RunProcess( const Path& inFilePath, const std::string& inArgs = "" );

    void SystemCall( const Path& inFilePath, const std::string& inArgs = "", bool inRunFromDirectory = true );

    // Runs a shell command, waits for it and returns its exit code; stdout and stderr go to OutOutput.
    int RunCommand( const std::string& inCommand, std::string& OutOutput );
    // The same, handing each line of output (without its newline) to inOnLine as it arrives.
    int RunCommand( const std::string& inCommand, const std::function<void( const std::string& )>& inOnLine );

    void CreateDirectory( const Path& inFilePath );

    // Opens a file with its default application / a folder in the file manager.
    void OpenFile( const Path& inFilePath );
    void OpenFolder( const Path& inFolderPath );
    // Opens the file manager with the file selected (its folder on Linux).
    void ShowInFileManager( const Path& inFilePath );
    // Opens a source file at a line in the code editor: $ME_CODE_EDITOR ("{file}" and "{line}" are
    // substituted) or VS Code ("code -g file:line").
    void OpenInCodeEditor( const std::string& inFile, int inLine );
    // Opens a folder as a workspace in the same code editor (the template's command word).
    void OpenFolderInCodeEditor( const std::string& inFolder );
    // Overrides the code editor command template (empty = $ME_CODE_EDITOR or VS Code).
    void SetCodeEditorCommand( const std::string& inCommand );
    // Starts a shell command without waiting for it.
    void RunDetached( const std::string& inCommand );

    void DeleteFile( const Path& inFilePath );

    // Moves a file (and its .meta sidecar, if any) into trashDirectory with a timestamped name.
    // Recoverable alternative to DeleteFile for editor operations. Returns false on failure.
    bool MoveToTrash( const Path& inFilePath, const std::string& trashDirectory );


    Buffer ReadBytes( const Path& inFilePath );

    // This process's resident memory (working set) in bytes, or 0 where the platform can't tell.
    uint64_t GetProcessMemoryBytes();
}
