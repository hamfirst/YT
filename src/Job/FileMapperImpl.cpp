
module;

#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/mman.h>

module YT:FileMapperImpl;

import std;

import :Types;
import :FileMapper;
import :MultiProducerMultiConsumer;
import :MultiProducerSingleConsumer;
import :Coroutine;
import :Wait;
import :ThreadHelpers;

namespace YT
{
    MappedFile::MappedFile(const StringView & file_name) noexcept
    {
        // 1. Open the file
        String file_name_copy(file_name);
        int fd = open(file_name_copy.data(), O_RDONLY);
        if (fd == -1)
        {
            return;
        }

        struct stat sb;
        if (fstat(fd, &sb) == -1)
        {
            close(fd);
            return;
        }

        void * mapped_data = mmap(nullptr, sb.st_size, PROT_READ, MAP_PRIVATE | MAP_POPULATE, fd, 0);

        if (mapped_data == MAP_FAILED)
        {
            close(fd);
            return;
        }

        m_FD = fd;
        m_Size = sb.st_size;
        m_Data = mapped_data;
    }

    MappedFile::MappedFile(MappedFile && rhs) noexcept
    {
        m_FD = rhs.m_FD;
        m_Data = rhs.m_Data;
        m_Size = rhs.m_Size;
        rhs.m_FD = -1;
        rhs.m_Data = nullptr;
        rhs.m_Size = 0;
    };

    MappedFile & MappedFile::operator=(MappedFile && rhs) noexcept
    {
        if (&rhs == this)
        {
            return *this;
        }

        Release();

        m_FD = rhs.m_FD;
        m_Data = rhs.m_Data;
        m_Size = rhs.m_Size;
        rhs.m_FD = -1;
        rhs.m_Data = nullptr;
        rhs.m_Size = 0;
        return *this;
    }

    MappedFile::~MappedFile() noexcept
    {
        Release();
    }

    [[nodiscard]] MaybeInvalid<Span<const std::byte>> MappedFile::GetData() const noexcept
    {
        return { static_cast<const std::byte *>(m_Data), m_Size };
    }

    MaybeInvalid<StringView> MappedFile::AsStringView() const noexcept
    {
        return { static_cast<char *>(m_Data), m_Size };
    }

    bool MappedFile::IsValid() const noexcept
    {
        return m_Data != nullptr;
    }

    MappedFile::operator bool() const noexcept
    {
        return IsValid();
    }

    void MappedFile::Release() noexcept
    {
        if (m_Data != nullptr)
        {
            munmap(m_Data, m_Size);
            m_Data = nullptr;
        }

        if (m_FD >= 0)
        {
            close(m_FD);
            m_FD = -1;
        }
    }

    bool FileMapper::CreateFileMapper() noexcept
    {
        if (g_FileMapper)
        {
            return true;
        }

        try
        {
            g_FileMapper = MakeUnique<FileMapper>();
            return true;
        }
        catch (...)
        {
            return false;
        }
    }

    FileMapper::FileMapper() noexcept :
        m_Semaphore(0)
    {
        int thread_index = 0;
        for (std::thread & thread : m_Threads)
        {
            thread = std::thread([this, thread_index]()
            {
                RunThread(thread_index);
            });

            ++thread_index;
        }
    }

    FileMapper::~FileMapper()
    {
        m_Running = false;

        m_Semaphore.release(NumThreads);

        for (std::thread & thread : m_Threads)
        {
            thread.join();
        }
    }

    void FileMapper::MapFile(const StringView & file_name, Function<void(MappedFile &&)> && callback) noexcept
    {
        InputData input_data
        {
            .m_FileName = String(file_name),
            .m_Callback = std::move(callback)
        };

        while (!m_InputQueue.TryEnqueue(std::move(input_data)))
        {
            std::this_thread::yield();
        }

        ++m_Requests;
        m_Semaphore.release();
    }

    void FileMapper::PushCoro(CoroBase * coro) noexcept
    {
        InputData input_data
        {
            .m_Coro = coro
        };

        while (!m_InputQueue.TryEnqueue(std::move(input_data)))
        {
            std::this_thread::yield();
        }

        ++m_Requests;
        m_Semaphore.release();
    }

    void FileMapper::SyncAll() const noexcept
    {
        while (true)
        {
            MonitorAddr(&m_Responses);
            if (m_Requests.load() == m_Responses.load())
            {
                break;
            }

            WaitForAddr(150000);
        }
    }

    void FileMapper::RunThread([[maybe_unused]] int thread_index) noexcept
    {
        MakeThreadLocalCoroutineAllocator();
        SetCurrentThreadContext(ThreadContextType::FileMapper);
        SetCurrentThreadPriority(ThreadPriority::Normal);
        SetCurrentThreadName(String("YTFileMap") + std::to_string(thread_index));

        while (m_Running)
        {
             m_Semaphore.acquire();

             InputData input_data;
             while (!m_InputQueue.TryDequeue(input_data))
             {
                 if (!m_Running)
                 {
                     return;
                 }

                 // Make sure we get 1:1 inputs to semaphore tokens, since TryDequeue can return false when
                 // there's data in the queue but no data in the next slot in the queue (yet)
                 std::this_thread::yield();
             }

             if (input_data.m_Coro)
             {
                 input_data.m_Coro->Resume();
             }
             else
             {
                 input_data.m_Callback(MappedFile{ input_data.m_FileName });
             }

             ++m_Responses;
        }
    }
}
