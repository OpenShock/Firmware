import { LedDraftMessage } from '#lib/_fbs/open-shock/serialization/local/led-draft-message.js';
import { LedPreviewColorMessage } from '#lib/_fbs/open-shock/serialization/local/led-preview-color-message.js';
import { LedPreviewPatternMessage } from '#lib/_fbs/open-shock/serialization/local/led-preview-pattern-message.js';
import { LedSetModeMessage } from '#lib/_fbs/open-shock/serialization/local/led-set-mode-message.js';
import { LocalToHubMessagePayload } from '#lib/_fbs/open-shock/serialization/local/local-to-hub-message-payload.js';
import { LocalToHubMessage } from '#lib/_fbs/open-shock/serialization/local/local-to-hub-message.js';
import { LedMode } from '#lib/_fbs/open-shock/serialization/types/led-mode.js';
import { ByteBuffer } from 'flatbuffers';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';

const socket = vi.hoisted(() => ({
  ConnectionState: 1,
  BufferedAmount: 0,
  Send: vi.fn<(data: Uint8Array) => boolean>(() => true),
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

describe('what goes out to the hub', () => {
  let control: typeof import('./ledControl.js');

  beforeEach(async () => {
    vi.resetModules();
    control = await import('./ledControl.js');
    socket.Send.mockClear();
    vi.useFakeTimers();
  });
  afterEach(() => {
    socket.BufferedAmount = 0;
    vi.useRealTimers();
  });

  const sent = () =>
    socket.Send.mock.calls.map(([data]) =>
      LocalToHubMessage.getRootAsLocalToHubMessage(new ByteBuffer(data))
    );
  const read = <T>(msg: LocalToHubMessage, payload: T): T => msg.payload(payload) as T;

  it('is the latest color, at 16 bits a channel, at most every 40 ms', () => {
    control.previewLedColor({ color: { r: 0.1, g: 0, b: 0 } });
    vi.advanceTimersByTime(0);
    for (let i = 1; i <= 10; i++) control.previewLedColor({ color: { r: i / 10, g: 0.5, b: -1 } });
    vi.advanceTimersByTime(39);
    expect(sent()).toHaveLength(1);
    vi.advanceTimersByTime(1);
    expect(sent()).toHaveLength(2);

    const color = read(sent()[1]!, new LedPreviewColorMessage());
    expect([color.red(), color.green(), color.blue()]).toEqual([65535, 32768, 0]);
    expect(color.target()).toBe(control.LedTarget.All);
    expect(color.signal()).toBe(control.LedSignal.Normal);
  });

  it('is the draft before the color it belongs to, with only the LEDs it is for', () => {
    control.previewLedColor({ color: { r: 1, g: 0, b: 0 }, target: control.LedTarget.Rgb });
    control.setLedDraft({ rgb: { critical: 65535, normal: 1 } });
    vi.runAllTimers();
    expect(sent().map((m) => m.payloadType())).toEqual([
      LocalToHubMessagePayload.LedDraftMessage,
      LocalToHubMessagePayload.LedPreviewColorMessage,
    ]);
    const draft = read(sent()[0]!, new LedDraftMessage());
    expect(draft.mono()).toBeNull();
    expect(draft.rgb()!.critical()).toBe(65535);
    expect(draft.rgb()!.normal()).toBe(1);
  });

  it('waits while the socket is still sending, and then is only the newest', () => {
    socket.BufferedAmount = 1;
    control.setLedDraft({ mono: { critical: 1, normal: 1 } });
    vi.advanceTimersByTime(200);
    expect(sent()).toHaveLength(0);
    control.setLedDraft({ mono: { critical: 2, normal: 2 } });
    socket.BufferedAmount = 0;
    vi.advanceTimersByTime(40);
    expect(sent()).toHaveLength(1);
    expect(read(sent()[0]!, new LedDraftMessage()).mono()!.normal()).toBe(2);
  });

  it('is a pattern without the queued color that would replace it', () => {
    control.previewLedColor({ color: { r: 1, g: 1, b: 1 } });
    control.previewLedPattern(control.LedPattern.EStopped);
    vi.runAllTimers();
    expect(sent()).toHaveLength(1);
    expect(read(sent()[0]!, new LedPreviewPatternMessage()).pattern()).toBe(
      control.LedPattern.EStopped
    );
  });

  it.each([
    ['all', LedMode.All],
    ['critical', LedMode.CriticalOnly],
    ['off', LedMode.Off],
  ] as const)('is the %s mode', (mode, expected) => {
    expect(control.setLedMode(mode)).toBe(1);
    expect(read(sent()[0]!, new LedSetModeMessage()).mode()).toBe(expected);
  });
});
