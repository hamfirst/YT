export module YT:Types;

import std;

namespace YT
{
    export constexpr std::size_t CacheLineSize = 64;

    /// Number of worker threads (including main thread)
    export class Threading
    {
    public:
        static constexpr std::size_t NumJobThreads = 4;
        static constexpr std::size_t NumBackgroundThreads = 4;
        static constexpr std::size_t NumFileMapperThreads = 8;
    };

    export template<typename T>
    using Vector = std::vector<T>;

    export using String = std::string;
    export using StringView = std::string_view;

    export template<typename K, typename V>
    using Map = std::unordered_map<K, V>;

    export template<typename T>
    using Set = std::unordered_set<T>;

    export template<typename K, typename V>
    using Pair = std::pair<K, V>;

    export template<typename K, typename V>
    auto MakePair(K && k, V && v) { return std::make_pair(std::forward<decltype(k)>(k), std::forward<decltype(v)>(v)); }

    export using Any = std::any;

    export template<typename T>
    using OptionalPtr = T*;

    export template<typename T>
    using RequiredPtr = T*;

    export template<typename T>
    using MaybeInvalid = T;

    export template<typename T>
    using OutRef = T&;

    export template<typename T>
    using UniquePtr = std::unique_ptr<T>;

    export template<typename T>
    using SharedPtr = std::shared_ptr<T>;

    export template<typename T, typename... Args>
    UniquePtr<T> MakeUnique(Args&&... args)
    {
        return std::make_unique<T>(std::forward<Args>(args)...);
    }

    export template<typename T, typename... Args>
    SharedPtr<T> MakeShared(Args&&... args)
    {
        return std::make_shared<T>(std::forward<Args>(args)...);
    }

    export template <typename T>
    using Optional = std::optional<T>;

    export template<typename T>
    using Function = std::function<T>;

    export template <typename T>
    using Span = std::span<T>;

    export template<typename T>
    Span<const std::byte> CreateByteSpan(const T & t)
    {
        return Span<const std::byte> { reinterpret_cast<const std::byte *>(&t), sizeof(t) };
    }

    export using Mutex = std::mutex;
    export using RecursiveMutex = std::recursive_mutex;
    export using BinarySemaphore = std::binary_semaphore;
    export using Thread = std::thread;

    constexpr int MaxInt = std::numeric_limits<int>::max();
    export using Semaphore = std::counting_semaphore<MaxInt>;

    export template<typename... Args>
    String Format(std::format_string<Args...> format, Args&&... args)
    {
        return std::format(format, std::forward<Args>(args)...);
    }

    export template <typename... Args>
    void PrintStr(StringView str)
    {
        std::println("{}", str);
    }

    export template <typename... Args>
    void Print(std::format_string<Args...> format, Args&&... args)
    {
        std::println(format, std::forward<Args>(args)...);
    }

    export enum class LogType
    {
        WindowManager,
        RenderManager,
        ShaderBuilder,
    };

    export template <typename... Args>
    void VerbosePrint([[maybe_unused]] LogType log_type, [[maybe_unused]] std::format_string<Args...> format,
        [[maybe_unused]] Args&&... args)
    {
        //std::println(format, std::forward<Args>(args)...);
    }

    export template <typename... Args>
    [[noreturn]] void FatalPrint(std::format_string<Args...> format, Args&&... args)
    {
        std::println(format, std::forward<Args>(args)...);
        std::breakpoint_if_debugging();

        std::abort();
    }

    export bool WarnCheck(bool condition) noexcept
    {
        if(!condition)
        {
            std::breakpoint_if_debugging();
        }

        return condition;
    }

    export using Exception = std::runtime_error;

    export struct ApplicationInitInfo final
    {
        StringView m_ApplicationName = "YTApplication";
        int m_ApplicationVersion = 1;

        std::size_t m_ThreadPoolSize = std::thread::hardware_concurrency();
        int m_UpdateRate = 60;
    };

    export struct WindowInitInfo final
    {
        String m_WindowName = "YTWindow";
        std::uint32_t m_Width = 800;
        std::uint32_t m_Height = 600;

        bool m_Fullscreen = false;
        bool m_Resizable = false;

        bool m_AlphaBackground = true;
    };

    export template <typename F>
    class ScopeExit
    {
    public:
        explicit ScopeExit(F && func) noexcept : m_Func(std::forward<F>(func)) {}
        ScopeExit(const ScopeExit &) = delete;
        ScopeExit & operator=(const ScopeExit &) = delete;
        ~ScopeExit() { if (m_Active) m_Func(); }

        void Release() noexcept { m_Active = false; }

    private:
        F m_Func;
        bool m_Active = true;
    };

}
