
module YT:DeferredFontLoadImpl;

import std;

import :Types;
import :FontLoad;
import :FontReference;
import :DeferredFontLoad;
import :Coroutine;

namespace YT
{
    Vector<UniquePtr<CoroBundle<void>>> g_DeferredFontLoadBundles;

    DeferredFontLoad::DeferredFontLoad(const Span<const std::byte> & font_data) noexcept
        : m_FontData(font_data)
    {
        contract_assert(g_DeferredFontLoadState == DeferredFontLoadState::PreStartup &&
            "DeferredFontLoad must be a global; Deferred loads have already been started so this font will not be loaded");

        m_Next = g_DeferredFontLoadHead;
        g_DeferredFontLoadHead = this;
    }

    DeferredFontLoad::DeferredFontLoad(const StringView & file_name) noexcept
        : m_FileName(file_name)
    {
        contract_assert(g_DeferredFontLoadState == DeferredFontLoadState::PreStartup &&
            "DeferredFontLoad must be a global; Deferred loads have already been started so this font will not be loaded");

        m_Next = g_DeferredFontLoadHead;
        g_DeferredFontLoadHead = this;
    }

    DeferredFontLoad::~DeferredFontLoad()
    {
        // A load is in at most one of these lists: pending before Start, teardown after it
        UnlinkFrom(g_DeferredFontLoadHead);
        UnlinkFrom(g_DeferredFontTeardownHead);
    }

    DeferredFontLoad::operator MaybeInvalid<const FontReference &> () const noexcept
    {
        return m_FontRef;
    }

    const FontReference * DeferredFontLoad::operator -> () const noexcept
    {
        return &m_FontRef;
    }

    MaybeInvalid<const FontReference &> DeferredFontLoad::operator * () const noexcept
    {
        return m_FontRef;
    }

    void DeferredFontLoad::Start() noexcept
    {
        contract_assert(g_DeferredFontLoadState == DeferredFontLoadState::PreStartup);
        g_DeferredFontLoadState = DeferredFontLoadState::Started;

        if (g_DeferredFontLoadHead == nullptr)
        {
            return;
        }

        Vector<DeferredFontLoad *> deferred_fonts;

        DeferredFontLoad * ptr = g_DeferredFontLoadHead;
        while (ptr != nullptr)
        {
            deferred_fonts.emplace_back(ptr);
            ptr = ptr->m_Next;
        }

        UniquePtr<CoroBundle<void>> loads = MakeUnique<CoroBundle<void>>();
        loads->Reserve(deferred_fonts.size());

        for (DeferredFontLoad * deferred_font : deferred_fonts)
        {
            loads->PushJob(deferred_font->AsyncLoad());
        }

        g_DeferredFontLoadBundles.emplace_back(std::move(loads));

        g_DeferredFontTeardownHead = g_DeferredFontLoadHead;
        g_DeferredFontLoadHead = nullptr;
    }

    void DeferredFontLoad::Finalize() noexcept
    {
        contract_assert(g_DeferredFontLoadState == DeferredFontLoadState::Started);
        g_DeferredFontLoadState = DeferredFontLoadState::Finalized;

        for (UniquePtr<CoroBundle<void>> & bundle : g_DeferredFontLoadBundles)
        {
            bundle->WaitForCompletion();
        }

        g_DeferredFontLoadBundles.clear();
    }

    void DeferredFontLoad::ReleaseAll(FontManager * font_manager) noexcept
    {
        Vector<DeferredFontLoad *> deferred_fonts;
        DeferredFontLoad * ptr = g_DeferredFontTeardownHead;
        while (ptr != nullptr)
        {
            deferred_fonts.emplace_back(ptr);
            ptr = ptr->m_Next;
        }

        for (DeferredFontLoad * deferred_font : deferred_fonts)
        {
            deferred_font->m_FontRef.Release(font_manager);
        }
    }

    InlineTask<> DeferredFontLoad::AsyncLoad()
    {
        if (m_FontData.data())
        {
            FontReference loaded = co_await LoadFontFromBorrowedMemory(m_FontData);
            m_FontRef = std::move(loaded);
        }
        else
        {
            FontReference loaded = co_await LoadFontFromFile(m_FileName);
            m_FontRef = std::move(loaded);
        }

        co_return;
    }

    void DeferredFontLoad::UnlinkFrom(DeferredFontLoad *& head) noexcept
    {
        for (DeferredFontLoad ** link = &head; *link != nullptr; link = &(*link)->m_Next)
        {
            if (*link == this)
            {
                *link = m_Next;
                m_Next = nullptr;
                return;
            }
        }
    }

}
