
module;

#include <stb_image.h>

module YT:DeferredImageLoadImpl;

import std;

import :Types;
import :ImageLoad;
import :ImageReference;
import :DeferredImageLoad;
import :RenderManager;
import :FileMapper;
import :Coroutine;

namespace YT
{
    Vector<UniquePtr<CoroBundle<void>>> g_DeferredImageLoadBundles;

    DeferredImageLoad::DeferredImageLoad(const Span<const std::byte> & image_data) noexcept
        : m_ImageData(image_data)
    {
        contract_assert(g_DeferredImageLoadState == DeferredImageLoadState::PreStartup &&
            "DeferredImageLoad must be a global; Deferred loads have already been started so this image will not be loaded");

        m_Next = g_DeferredImageLoadHead;
        g_DeferredImageLoadHead = this;
    }

    DeferredImageLoad::DeferredImageLoad(const StringView & file_name) noexcept
        : m_FileName(file_name)
    {
        contract_assert(g_DeferredImageLoadState == DeferredImageLoadState::PreStartup &&
            "DeferredImageLoad must be a global; Deferred loads have already been started so this image will not be loaded");

        m_Next = g_DeferredImageLoadHead;
        g_DeferredImageLoadHead = this;
    }

    DeferredImageLoad::~DeferredImageLoad()
    {
        DeferredImageLoad * ptr = g_DeferredImageLoadHead;
        DeferredImageLoad ** prev = &g_DeferredImageLoadHead;
        while (ptr != this && ptr)
        {
            prev = &ptr->m_Next;
            ptr = ptr->m_Next;
        }

        if (ptr)
        {
            *prev = ptr->m_Next;
        }
    }

    DeferredImageLoad::operator MaybeInvalid<const ImageReference &> () const noexcept
    {
        return m_ImageRef;
    }

    const ImageReference * DeferredImageLoad::operator -> () const noexcept
    {
        return &m_ImageRef;
    }

    MaybeInvalid<const ImageReference &> DeferredImageLoad::operator * () const noexcept
    {
        return m_ImageRef;
    }

    void DeferredImageLoad::Start() noexcept
    {
        contract_assert(g_DeferredImageLoadState == DeferredImageLoadState::PreStartup);
        g_DeferredImageLoadState = DeferredImageLoadState::Started;

        if (!g_DeferredImageLoadHead)
        {
            return;
        }

        Vector<DeferredImageLoad*> deferred_images;

        DeferredImageLoad * ptr = g_DeferredImageLoadHead;
        while (ptr != nullptr)
        {
            deferred_images.emplace_back(ptr);
            ptr = ptr->m_Next;
        }

        UniquePtr<CoroBundle<void>> loads = MakeUnique<CoroBundle<void>>();
        loads->Reserve(deferred_images.size());

        for (DeferredImageLoad * ptr : deferred_images)
        {
            loads->PushJob(ptr->AsyncLoad());
        }

        g_DeferredImageLoadBundles.emplace_back(std::move(loads));

        g_DeferredImageLoadHead = nullptr;
    }

    void DeferredImageLoad::Finalize() noexcept
    {
        contract_assert(g_DeferredImageLoadState == DeferredImageLoadState::Started);
        g_DeferredImageLoadState = DeferredImageLoadState::Finalized;

        for (UniquePtr<CoroBundle<void>> & bundle : g_DeferredImageLoadBundles)
        {
            bundle->WaitForCompletion();
        }

        g_DeferredImageLoadBundles.clear();
    }

    InlineTask<> DeferredImageLoad::AsyncLoad()
    {
        if (m_ImageData.data())
        {
            m_ImageRef = co_await LoadImageFromMemory(m_ImageData);
        }
        else
        {
            ImageReference reference = co_await LoadImageFromFile(m_FileName);
            m_ImageRef = std::move(reference);
        }

        co_return;
    }
}
