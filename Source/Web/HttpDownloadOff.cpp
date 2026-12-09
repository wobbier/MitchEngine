#include "PCH.h"

#include "HttpDownload.h"
#include "CLog.h"

// Web::DownloadFile for targets without HTTP (CommonTarget.HasHttp false, e.g. the Lean flavor).
// The build compiles this file instead of HttpDownload.cpp there, so neither WinHTTP nor libcurl
// is linked; downloads fail with a log line instead.

namespace Web
{
    bool DownloadFile( const std::string& inURL, const Path& outPath )
    {
        YIKES_FMT( "HTTP is not available in this build: %s was not downloaded", inURL.c_str() );
        return false;
    }


    bool SplitUrl( std::string url, std::string& baseUrl, std::string& path, bool& isSecure )
    {
        size_t protocolEnd = url.find( "://" );
        isSecure = protocolEnd != std::string::npos && url.substr( 0, protocolEnd ) == "https";

        size_t domainStart = ( protocolEnd == std::string::npos ) ? 0 : protocolEnd + 3;
        size_t domainEnd = url.find( '/', domainStart );
        if( domainEnd == std::string::npos )
        {
            baseUrl = url.substr( domainStart );
            path = "/";
            return true;
        }

        baseUrl = url.substr( domainStart, domainEnd - domainStart );
        path = url.substr( domainEnd );
        return true;
    }
}
