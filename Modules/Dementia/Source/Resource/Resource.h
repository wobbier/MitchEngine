#pragma once
#include <Path.h>

#include "Pointers.h"
#include <cstddef>
#include <cstdint>

class ResourceCache;
struct MetaBase;

class Resource
{
    friend class ResourceCache;
public:
    Resource() = delete;

    bool IsCached() const;

    ResourceCache* GetResourceCache();
    const ResourceCache* GetResourceCache() const;

    const Path& GetPath() const;
    const std::size_t GetResourceType() const;

    SharedPtr<MetaBase> GetMetadata();

    virtual bool Load();
    virtual void Reload();

    // Async loading (ResourceCache::GetAsync). LoadAsync runs on a loader thread and must only do
    // CPU work (file IO, decoding): no GPU calls, no engine state. FinishAsyncLoad then completes
    // the load on the main thread (GPU upload). Types that don't override these load with Load().
    virtual bool SupportsAsyncLoad() const;
    virtual bool LoadAsync();
    virtual bool FinishAsyncLoad();
    // True when LoadAsync + FinishAsyncLoad may run again on the same object, after a failed load
    // or over what an earlier one built (ResourceCache::ReloadAsync).
    virtual bool SupportsAsyncReload() const;
    // What FinishAsyncLoad is about to hand to the GPU, in bytes, for types whose uploads should be
    // spread over frames (0: not budgeted). Asked on the main thread once the background part is
    // done, with the cache's load queue locked: answer from members, call nothing in the cache.
    // ResourceCache::PumpAsyncLoads holds budgeted loads to its upload budget.
    virtual std::size_t GetPendingUploadBytes() const;

    // GetAsync caches a resource at once; it's usable when it's no longer loading.
    bool IsLoading() const;
    bool HasLoadFailed() const;

protected:
    Resource( const Path& path );
    virtual ~Resource();
    Path FilePath;
    SharedPtr<MetaBase> Metadata = nullptr;

private:
    void SetMetadata( SharedPtr<MetaBase> metadata );

    ResourceCache* Resources = nullptr;
    std::size_t ResourceType;
    // Written on the main thread only (the loader threads only run LoadAsync).
    enum class LoadState : uint8_t
    {
        Ready,
        Loading,
        Failed
    };
    LoadState m_loadState = LoadState::Ready;
    // A first-time cook the loader thread runs before LoadAsync (tools builds; ResourceCache).
    SharedPtr<MetaBase> m_pendingExport;
};
