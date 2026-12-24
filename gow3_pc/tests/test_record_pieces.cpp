// SPDX-License-Identifier: GPL-2.0-or-later
// Recorded commands handed to the Vulkan recording thread in pieces (RecordChunk::Cut, Finish and Run,
// video_core/renderer_vulkan/vk_scheduler.h): every command runs once, in order, with its data whole, and is destroyed
// once, while the other thread goes on recording into the same chunk. Chunks come back empty and are used again, also as
// whole chunks. Commands here only count; no Vulkan device needed.

#include "video_core/renderer_vulkan/vk_scheduler.h"

#undef NDEBUG
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <thread>

namespace {

using Vulkan::RecordChunk;

/// Part of every command: counts the copies alive.
struct Token {
    explicit Token(std::atomic<long>& alive_) : alive{&alive_} {
        ++*alive;
    }
    Token(const Token& other) : Token{*other.alive} {}
    Token(Token&& other) noexcept : Token{*other.alive} {}
    ~Token() {
        --*alive;
    }
    std::atomic<long>* alive;
};

/// The two sides as in vk_scheduler.cpp (HandOverPieces, RunHandedPieces).
struct Recording {
    Vulkan::HandoverList<RecordChunk::Piece> handed;
    Vulkan::HandoverList<RecordChunk> returned;
    std::atomic<u64> pieces_recorded{0};
    std::atomic<bool> stop{false};
    std::atomic<long> alive{0};
    u64 commands_run = 0; ///< by the thread that runs commands

    std::unique_ptr<RecordChunk> chunk;
    std::vector<std::unique_ptr<RecordChunk>> full;
    u64 pieces_handed = 0, chunks_made = 0, commands = 0, bytes = 0;

    std::unique_ptr<RecordChunk> Acquire() {
        if (RecordChunk* const back = returned.TakeNewest()) {
            assert(back->Empty() && back->Size() == 0 && back->PendingSize() == 0);
            return std::unique_ptr<RecordChunk>{back};
        }
        ++chunks_made;
        return std::make_unique<RecordChunk>();
    }

    void Record(size_t data_bytes) {
        if (RecordChunk::Capacity - chunk->Size() < data_bytes + 1024) {
            full.push_back(std::move(chunk));
            chunk = Acquire();
        }
        auto* const data = static_cast<u8*>(chunk->Allocate(data_bytes, 8));
        assert(data);
        const u64 number = commands++;
        std::memset(data, int(number * 7 & 255), data_bytes);
        const bool pushed = chunk->Push([this, number, data, data_bytes, token = Token{alive}](vk::CommandBuffer) {
            assert(number == commands_run++);
            for (size_t i = 0; i < data_bytes; ++i) {
                assert(data[i] == (number * 7 & 255));
            }
        });
        assert(pushed);
        bytes += data_bytes;
    }

    void HandOver() {
        const auto hand_over = [this](RecordChunk::Piece* piece) {
            ++pieces_handed;
            handed.Push(piece);
        };
        for (auto& whole : full) {
            hand_over(whole.release()->Finish());
        }
        full.clear();
        if (!chunk->Empty()) {
            if (chunk->Size() < RecordChunk::PiecesEnd) {
                hand_over(chunk->Cut());
                assert(chunk->Empty() && chunk->PendingSize() == 0 && chunk->Size() % 64 == 0);
            } else {
                hand_over(chunk.release()->Finish());
                chunk = Acquire();
            }
        }
    }

    void WaitForPieces() {
        while (pieces_recorded.load(std::memory_order_acquire) != pieces_handed) {
            std::this_thread::yield();
        }
        assert(commands_run == commands && alive.load() == 0);
    }

    void RunPieces() {
        u64 recorded = 0;
        while (true) {
            RecordChunk::Piece* piece = handed.TakeAll();
            if (!piece) {
                if (stop.load(std::memory_order_acquire) && handed.Empty()) {
                    return;
                }
                continue;
            }
            do {
                RecordChunk::Piece* const next = piece->next_handed;
                if (RecordChunk* const back = RecordChunk::Run(*piece, vk::CommandBuffer{})) {
                    returned.Push(back);
                }
                ++recorded;
                piece = next;
            } while (piece);
            pieces_recorded.store(recorded, std::memory_order_release);
        }
    }
};

/// `usual_bytes` and `most_bytes`: data per command, the larger one now and then.
void Round(unsigned seed, u64 commands, size_t usual_bytes, size_t most_bytes, unsigned per_hand_over) {
    Recording recording;
    recording.chunk = recording.Acquire();
    std::thread recorder{[&] { recording.RunPieces(); }};
    std::minstd_rand random{seed};
    u64 whole = 0;
    while (recording.commands < commands) {
        recording.Record(1 + random() % (random() % 50 ? usual_bytes : most_bytes));
        if (random() % per_hand_over == 0) {
            recording.HandOver();
        }
        if (random() % 5000 == 0) {
            recording.HandOver();
            recording.WaitForPieces();
            // As after a change to whole chunks: the open one starts over, runs as a whole and is used on.
            recording.chunk->Rewind();
            for (int i = 0; i < 3; ++i) {
                recording.Record(1 + random() % usual_bytes);
                assert(recording.chunk->PendingSize() == recording.chunk->Size());
            }
            recording.chunk->Execute(vk::CommandBuffer{});
            assert(recording.chunk->Empty() && recording.chunk->Size() == 0);
            assert(recording.commands_run == recording.commands && recording.alive.load() == 0);
            ++whole;
        }
    }
    recording.HandOver();
    recording.WaitForPieces();
    recording.stop.store(true, std::memory_order_release);
    recorder.join();
    // Every chunk came back except the open one.
    u64 back = 0;
    while (RecordChunk* const chunk = recording.returned.TakeNewest()) {
        assert(chunk->Empty() && chunk->Size() == 0);
        delete chunk;
        ++back;
    }
    assert(back + 1 == recording.chunks_made);
    std::printf("  %llu commands, %llu KiB, %llu pieces, %llu chunks made, %llu times whole\n",
                static_cast<unsigned long long>(recording.commands),
                static_cast<unsigned long long>(recording.bytes / 1024),
                static_cast<unsigned long long>(recording.pieces_handed),
                static_cast<unsigned long long>(recording.chunks_made), static_cast<unsigned long long>(whole));
}

} // namespace

int main() {
    std::thread([] {
        std::this_thread::sleep_for(std::chrono::seconds(240));
        std::fprintf(stderr, "record-pieces-test: a piece was lost\n");
        std::_Exit(1);
    }).detach();
    // A fence per command, as Uncharted 3's compute releases.
    Round(1, 1'000'000, 100, 2000, 1);
    // Batches of draws.
    Round(2, 500'000, 600, 20'000, 40);
    // Commands that fill a chunk alone, and batches longer than one.
    Round(3, 60'000, 9000, 120'000, 25);
    std::printf("record-pieces-test: ok\n");
    return 0;
}
