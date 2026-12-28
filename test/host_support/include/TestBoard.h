#pragma once

// Runs a test as another board than the fixed one in openshock_board.h.
#include "BoardDescriptor.h"
#include "OpenShock.h"

namespace OpenShock::HostTest {
  /// @brief Board::Get() (and the name and chip views) serve `desc` until this goes out of scope.
  ///
  /// Board::Detail::state is a read-only view of an object BoardDescriptor.cpp keeps writable, so writing through it
  /// is well-defined. Firmware never does; only Board::Init() sets the board there.
  class ScopedBoard {
    DISABLE_COPY(ScopedBoard);
    DISABLE_MOVE(ScopedBoard);

  public:
    explicit ScopedBoard(const BoardDescriptor& desc, bool stamped = true)
      : m_saved(Board::Detail::state)
    {
      auto& state   = const_cast<Board::Detail::State&>(Board::Detail::state);
      state.desc    = desc;
      state.stamped = stamped;
      state.name    = state.desc.board;
      state.chip    = state.desc.chip;
    }
    ~ScopedBoard() { const_cast<Board::Detail::State&>(Board::Detail::state) = m_saved; }

  private:
    Board::Detail::State m_saved;
  };
}  // namespace OpenShock::HostTest
