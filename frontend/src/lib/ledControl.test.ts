import { describe, expect, it, vi } from 'vitest';
import { commitLedDraft, isCurrentDraft, setLedDraft } from './ledControl.js';

vi.mock('#lib/WebSocketClient.js', () => ({
  ConnectionState: { CONNECTED: 1 },
  WebSocketClient: { Instance: { ConnectionState: 1, BufferedAmount: 0, Send: () => true } },
}));

describe('brightness draft acknowledgements', () => {
  it('ignores old expiry both before and after the next edit flushes', () => {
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
