import { describe, expect, it, vi } from 'vitest';

const socket = vi.hoisted(() => ({
  ConnectionState: 1,
  BufferedAmount: 0,
  Send: vi.fn(() => true),
  addConnectionStateChangeHandler: vi.fn<(stateChanged: (state: number) => void) => void>(),
}));

vi.mock('#lib/WebSocketClient.js', () => ({
  ConnectionState: { CONNECTED: 1 },
  WebSocketClient: { Instance: socket },
}));

it('drops queued edits on disconnect and refuses to commit a failed send', async () => {
  vi.resetModules();
  const { commitLedDraft, setLedDraft } = await import('./ledControl.js');
  socket.Send.mockClear();
  socket.addConnectionStateChangeHandler.mockClear();
  vi.useFakeTimers();
  try {
    setLedDraft({ mono: { normal: 10, critical: 20 } });
    socket.addConnectionStateChangeHandler.mock.calls[0]![0](0);
    vi.runAllTimers();
    expect(commitLedDraft()).toBeNull();
    expect(socket.Send).not.toHaveBeenCalled();
    setLedDraft({ mono: { normal: 10, critical: 20 } });
    socket.Send.mockReturnValueOnce(false);
    expect(commitLedDraft()).toBeNull();
    expect(socket.Send).toHaveBeenCalledTimes(1);
  } finally {
    vi.useRealTimers();
  }
});

describe('brightness draft acknowledgements', () => {
  it('ignores old expiry both before and after the next edit flushes', async () => {
    vi.resetModules();
    const { commitLedDraft, isCurrentDraft, setLedDraft } = await import('./ledControl.js');
    vi.useFakeTimers();
    try {
      setLedDraft({ mono: { normal: 10, critical: 20 } });
      vi.runAllTimers();
      expect(isCurrentDraft(1)).toBe(true);
      setLedDraft({ mono: { normal: 20, critical: 30 } });
      expect(isCurrentDraft(1)).toBe(false);
      expect(commitLedDraft()).toBe(3);
      expect(isCurrentDraft(1)).toBe(false);
      expect(isCurrentDraft(2)).toBe(true);
    } finally {
      vi.useRealTimers();
    }
  });
});
