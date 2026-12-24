/************************************************************************
 *
 *  xmr - PDF Text Worker
 *
 *  FILE:      PdfTextWorker.cpp
 *
 *  PURPOSE:   See PdfTextWorker.h. The caller and the worker share State
 *             under one mutex, which is never held while a page is read.
 *             Opening another document raises `document`; work done for
 *             the one before is then dropped.
 *
 *  Update:    2026.12 Created for xmr, port of WinMR
 *
 ************************************************************************/

#include "core/PdfTextWorker.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

namespace xmr::pdf {
namespace {

constexpr std::size_t kCacheBytes = 64U * 1024 * 1024;
constexpr auto kIdle = std::chrono::seconds(5);   // until the file is let go of
using Clock = std::chrono::steady_clock;

bool OfSearch(const TextWorker::Answer& answer)
{
    return answer.kind != TextWorker::Answer::Kind::Page && answer.kind != TextWorker::Answer::Kind::Copied;
}

} // namespace

struct TextWorker::State {
    using Lock = std::unique_lock<std::mutex>;
    struct Kept {
        std::shared_ptr<const PageText> text;
        std::uint64_t used = 0;
        std::size_t Bytes() const
        {
            return text->text.size() * sizeof(wchar_t) + text->boxes.size() * sizeof(TextBox);
        }
    };
    struct FindTask {
        Query query;
        int step = 0;   // pages done
        bool scans = false;
        Clock::time_point started;
        Clock::time_point told;
    };
    struct CopyTask {
        Place from;
        Place to;
        int page = 0;
        std::wstring text;
    };

    std::function<void()> notify;
    std::mutex mutex;
    std::condition_variable wake;
    std::condition_variable found;
    bool stop = false;
    std::uint64_t document = 0;
    std::filesystem::path path;
    int pages = 0;   // 0 without a document
    std::map<int, Kept> kept;
    std::size_t bytes = 0;
    std::uint64_t clock = 0;
    std::vector<int> wishes;
    std::optional<FindTask> find;
    std::optional<CopyTask> copy;
    std::uint64_t findNumber = 0;
    std::uint64_t copyNumber = 0;
    std::vector<Answer> answers;

    // The worker's own.
    std::uint64_t current = 0;
    std::filesystem::path file;
    std::unique_ptr<Document> source;
    bool unreadable = false;   // the file does not open; tried once
    std::thread thread;

    // Drops the pages used longest ago.
    void Trim(int page)
    {
        while (bytes > kCacheBytes && kept.size() > 1) {
            auto oldest = kept.end();
            for (auto it = kept.begin(); it != kept.end(); ++it) {
                if (it->first != page && (oldest == kept.end() || it->second.used < oldest->second.used)) {
                    oldest = it;
                }
            }
            bytes -= oldest->second.Bytes();
            kept.erase(oldest);
        }
    }

    PageText Read(int page)
    {
        try {
            if (!source && !unreadable) {
                unreadable = true;
                source = OpenDocument(ReadPdfFile(file));
                unreadable = false;
            }
            if (source && page < static_cast<int>(source->Pages().size())) {
                return source->Text(page);
            }
        } catch (const std::exception&) {
            // A page that cannot be read has no text.
        }
        return {};
    }

    // Takes the lock held and returns with it held; null when the document
    // was replaced meanwhile.
    std::shared_ptr<const PageText> Load(Lock& lock, int page)
    {
        const auto known = kept.find(page);
        if (known != kept.end()) {
            known->second.used = ++clock;
            return known->second.text;
        }
        lock.unlock();
        auto text = std::make_shared<const PageText>(Read(page));
        lock.lock();
        if (stop || document != current) {
            return nullptr;
        }
        auto& slot = kept[page];
        slot = {text, ++clock};
        bytes += slot.Bytes();
        Trim(page);
        Answer answer;
        answer.page = page;
        answers.push_back(std::move(answer));
        return text;
    }

    void Notify(Lock& lock)
    {
        lock.unlock();
        notify();
        lock.lock();
    }

    /*************************************************************************
     * FindStep
     *
     * Searches one page. The page the search starts on comes twice: first
     * the part past the start, and at the very end the whole of it.
     *
     *************************************************************************/
    void FindStep(Lock& lock)
    {
        const auto number = findNumber;
        const Query query = find->query;
        const int step = find->step;
        const int start = std::clamp(query.from.page, 0, pages - 1);
        const int page = ((start + (query.backwards ? -step : step)) % pages + pages) % pages;
        const auto text = Load(lock, page);
        if (!text || !find || findNumber != number) {
            return;
        }
        find->scans = find->scans || text->scanned;

        lock.unlock();
        auto matches = FindInText(text->text, query.text, query.options);
        lock.lock();
        if (stop || document != current || !find || findNumber != number) {
            return;
        }
        if (step == 0) {
            std::erase_if(matches, [&](const TextRange& match) {
                return query.backwards ? match.end > query.from.at : match.start < query.from.at;
            });
        }
        Answer answer;
        answer.page = page;
        if (matches.empty() && step < pages) {
            ++find->step;
            const auto now = Clock::now();
            // Short searches end without a word about their progress.
            if (now - find->started > std::chrono::milliseconds(300) &&
                now - find->told > std::chrono::milliseconds(100)) {
                find->told = now;
                answer.kind = Answer::Kind::Searching;
                answers.push_back(std::move(answer));
                Notify(lock);
            }
            return;
        }
        if (matches.empty()) {
            answer.kind = Answer::Kind::Missing;
            answer.scans = find->scans;
        } else {
            answer.kind = Answer::Kind::Found;
            answer.range = query.backwards ? matches.back() : matches.front();
            answer.wrapped = step == pages || (step > 0 && (query.backwards ? page > start : page < start));
        }
        find.reset();
        answers.push_back(std::move(answer));
        found.notify_all();
        Notify(lock);
    }

    void CopyStep(Lock& lock)
    {
        const auto number = copyNumber;
        const int page = copy->page;
        const auto text = Load(lock, page);
        if (!text || !copy || copyNumber != number) {
            return;
        }
        if (page > copy->from.page) {
            copy->text += L'\n';
        }
        const auto length = text->text.size();
        const auto start = page == copy->from.page ? std::min(copy->from.at, length) : 0;
        const auto end = page == copy->to.page ? std::min(copy->to.at, length) : length;
        copy->text.append(text->text, start, end > start ? end - start : 0);
        if (++copy->page <= copy->to.page) {
            return;
        }
        Answer answer;
        answer.kind = Answer::Kind::Copied;
        answer.text = std::move(copy->text);
        copy.reset();
        answers.push_back(std::move(answer));
        Notify(lock);
    }

    void Run()
    {
        Lock lock(mutex);
        const auto ready = [this]() {
            return stop || document != current || !wishes.empty() || find.has_value() || copy.has_value();
        };
        while (!stop) {
            if (!ready()) {
                if (!source) {
                    wake.wait(lock, ready);
                } else if (!wake.wait_for(lock, kIdle, ready)) {
                    lock.unlock();
                    source.reset();
                    lock.lock();
                }
                continue;
            }
            if (document != current) {
                current = document;
                file = path;
                unreadable = false;
                lock.unlock();
                source.reset();
                lock.lock();
                continue;
            }
            try {
                if (!wishes.empty()) {
                    const int page = wishes.front();
                    wishes.erase(wishes.begin());
                    if (Load(lock, page)) {
                        Notify(lock);
                    }
                } else if (find) {
                    FindStep(lock);
                } else {
                    CopyStep(lock);
                }
            } catch (const std::exception&) {
                // Out of memory: give up the task rather than the program.
                if (!lock.owns_lock()) {
                    lock.lock();
                }
                for (const auto kind : {Answer::Kind::Missing, Answer::Kind::Copied}) {
                    if (kind == Answer::Kind::Missing ? find.has_value() : copy.has_value()) {
                        Answer answer;
                        answer.kind = kind;
                        answers.push_back(std::move(answer));
                    }
                }
                find.reset();
                copy.reset();
                found.notify_all();
                Notify(lock);
            }
        }
    }
};

TextWorker::TextWorker(std::function<void()> notify)
    : state(std::make_unique<State>())
{
    state->notify = std::move(notify);
    state->thread = std::thread([this]() { state->Run(); });
}

TextWorker::~TextWorker()
{
    {
        const std::lock_guard lock(state->mutex);
        state->stop = true;
    }
    state->wake.notify_all();
    state->thread.join();
}

void TextWorker::Open(const std::filesystem::path& path, int pageCount)
{
    {
        const std::lock_guard lock(state->mutex);
        ++state->document;
        state->kept.clear();
        state->bytes = 0;
        state->wishes.clear();
        state->find.reset();
        state->copy.reset();
        state->answers.clear();
        state->path = path;
        state->pages = std::max(0, pageCount);
    }
    state->wake.notify_all();
    state->found.notify_all();
}

void TextWorker::Close()
{
    Open({}, 0);
}

std::shared_ptr<const PageText> TextWorker::Text(int page)
{
    const std::lock_guard lock(state->mutex);
    const auto entry = state->kept.find(page);
    if (entry == state->kept.end()) {
        return nullptr;
    }
    entry->second.used = ++state->clock;
    return entry->second.text;
}

void TextWorker::Want(std::vector<int> pages)
{
    {
        const std::lock_guard lock(state->mutex);
        std::erase_if(pages, [this](int page) { return page < 0 || page >= state->pages; });
        state->wishes = std::move(pages);
    }
    state->wake.notify_all();
}

void TextWorker::Find(Query query)
{
    {
        const std::lock_guard lock(state->mutex);
        if (state->pages == 0) {
            return;
        }
        // An answer to the search before must not pass for one to this.
        std::erase_if(state->answers, OfSearch);
        ++state->findNumber;
        state->find.emplace();
        state->find->query = std::move(query);
        state->find->started = Clock::now();
    }
    state->wake.notify_all();
}

void TextWorker::CancelFind()
{
    const std::lock_guard lock(state->mutex);
    ++state->findNumber;
    state->find.reset();
    std::erase_if(state->answers, OfSearch);
}

bool TextWorker::WaitFind(unsigned milliseconds)
{
    std::unique_lock lock(state->mutex);
    return state->found.wait_for(lock, std::chrono::milliseconds(milliseconds), [this]() { return !state->find; });
}

void TextWorker::Copy(Place from, Place to)
{
    {
        const std::lock_guard lock(state->mutex);
        if (state->pages == 0) {
            return;
        }
        ++state->copyNumber;
        state->copy.emplace();
        state->copy->from = from;
        state->copy->to = {std::min(to.page, state->pages - 1), to.at};
        state->copy->page = from.page;
    }
    state->wake.notify_all();
}

void TextWorker::CancelCopy()
{
    const std::lock_guard lock(state->mutex);
    ++state->copyNumber;
    state->copy.reset();
    std::erase_if(state->answers, [](const Answer& answer) { return answer.kind == Answer::Kind::Copied; });
}

std::vector<TextWorker::Answer> TextWorker::Take()
{
    const std::lock_guard lock(state->mutex);
    return std::exchange(state->answers, {});
}

} // namespace xmr::pdf
