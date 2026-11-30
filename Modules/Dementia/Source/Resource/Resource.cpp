#include <Resource/Resource.h>

#include <Resource/ResourceCache.h>

Resource::Resource( const Path& path )
    : FilePath( path )
{
}

Resource::~Resource()
{
    Metadata.reset();
    Metadata = nullptr;
}

void Resource::SetMetadata( SharedPtr<MetaBase> metadata )
{
    Metadata = metadata;
}

bool Resource::IsCached() const
{
    return Resources != nullptr;
}

ResourceCache* Resource::GetResourceCache()
{
    return Resources;
}

const ResourceCache* Resource::GetResourceCache() const
{
    return Resources;
}

const Path& Resource::GetPath() const
{
    return FilePath;
}

const std::size_t Resource::GetResourceType() const
{
    return ResourceType;
}

SharedPtr<MetaBase> Resource::GetMetadata()
{
    return Metadata;
}

bool Resource::Load()
{
    return true;
}

void Resource::Reload()
{

}


bool Resource::SupportsAsyncLoad() const
{
    return false;
}


bool Resource::LoadAsync()
{
    return true;
}


bool Resource::FinishAsyncLoad()
{
    return Load();
}


bool Resource::SupportsAsyncReload() const
{
    return false;
}


std::size_t Resource::GetPendingUploadBytes() const
{
    return 0;
}


bool Resource::IsLoading() const
{
    return m_loadState == LoadState::Loading;
}


bool Resource::HasLoadFailed() const
{
    return m_loadState == LoadState::Failed;
}
