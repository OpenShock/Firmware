import { LedDraftMessage } from '#lib/_fbs/open-shock/serialization/local/led-draft-message.js';
import { LedOverrideEnd } from '#lib/_fbs/open-shock/serialization/local/led-override-end.js';
import { LedOverrideStopMessage } from '#lib/_fbs/open-shock/serialization/local/led-override-stop-message.js';
import { LedRequestError } from '#lib/_fbs/open-shock/serialization/local/led-request-error.js';
import { LocalToHubMessagePayload } from '#lib/_fbs/open-shock/serialization/local/local-to-hub-message-payload.js';
import { LocalToHubMessage } from '#lib/_fbs/open-shock/serialization/local/local-to-hub-message.js';
import { LedOverrideLayer } from '#lib/_fbs/open-shock/serialization/types/led-override-layer.js';
import { LedPattern } from '#lib/_fbs/open-shock/serialization/types/led-pattern.js';
import { dispatchLedNotice } from '#lib/ledControl.js';
import type { Config } from '#lib/mappers/ConfigMapper.js';
import { hubState } from '#lib/stores/index.js';
import { ConnectionState, WebSocketClient } from '#lib/WebSocketClient.js';
import { cleanup, render, screen } from '@testing-library/svelte';
import { ByteBuffer } from 'flatbuffers';
import { toast } from 'svelte-sonner';
import { afterEach, beforeEach, expect, it, vi } from 'vitest';
import LedSection from './LedSection.svelte';

vi.mock('svelte-sonner', () => ({ toast: { error: vi.fn(), success: vi.fn() } }));

let clock = 0;
const sent: { normal?: number; type: LocalToHubMessagePayload; seq: number }[] = [];
const types = () => sent.map((m) => m.type);

// Every LED message has its seq in the same first field, so any of their classes reads it
function readSeq(msg: LocalToHubMessage): number {
  const payload = new LedOverrideStopMessage();
  msg.payload(payload);
  return payload.seq();
}

beforeEach(() => {
  // Later in every test: ledControl keeps the time it last sent at
  vi.useFakeTimers({ now: (clock += 1_000_000) });
  vi.spyOn(WebSocketClient.Instance, 'ConnectionState', 'get').mockReturnValue(
    ConnectionState.CONNECTED
  );
  vi.spyOn(WebSocketClient.Instance, 'Send').mockImplementation((data) => {
    const msg = LocalToHubMessage.getRootAsLocalToHubMessage(new ByteBuffer(data as Uint8Array));
    const draft = new LedDraftMessage();
    if (msg.payloadType() === LocalToHubMessagePayload.LedDraftMessage) msg.payload(draft);
    sent.push({
      type: msg.payloadType(),
      seq: readSeq(msg),
      normal: draft.bb ? draft.rgb()?.normal() : undefined,
    });
    return true;
  });
  vi.mocked(toast.error).mockClear();
  vi.mocked(toast.success).mockClear();
  sent.length = 0;
  hubState.clientId = 1;
  hubState.config = {
    led: {
      mode: 'all',
      mono: { present: false, critical: 0, normal: 0 },
      rgb: { present: true, critical: 40000, normal: 5140 },
      rgbWarnAbove: 60000,
    },
  } as Config;
  render(LedSection);
});
afterEach(() => {
  cleanup();
  hubState.config = null;
  hubState.ledStatus = null;
  vi.useRealTimers();
  vi.restoreAllMocks();
});

async function press(key: string, name = /^Normal/) {
  const slider = screen.getByRole('slider', { name });
  slider.dispatchEvent(new KeyboardEvent('keydown', { key, bubbles: true, cancelable: true }));
  await settle();
}
// Not tick(): that waits on the timers faked here
const settle = () => vi.advanceTimersByTimeAsync(50);
const saveButton = () => screen.getByRole('button', { name: /Save Brightness/ });

function refuse(seq: number, error: LedRequestError) {
  dispatchLedNotice({ kind: 'failed', error, owner: 1, seq });
}

it('has nothing to save once a slider is back where it was', async () => {
  await press('ArrowRight');
  expect(saveButton()).toBeEnabled();
  await press('ArrowLeft');
  expect(saveButton()).toBeDisabled();
  expect(types()).toContain(LocalToHubMessagePayload.LedOverrideStopMessage);
});

it('sends the draft again before saving, as the hub may have refused it', async () => {
  await press('ArrowRight');
  const draft = sent.find((m) => m.type === LocalToHubMessagePayload.LedDraftMessage)!;
  refuse(draft.seq, LedRequestError.LedTestRunning);
  sent.length = 0;

  saveButton().click();
  await settle();
  expect(types()).toEqual([
    LocalToHubMessagePayload.LedDraftMessage,
    LocalToHubMessagePayload.LedCommitDraftMessage,
  ]);
});

it('gives the reason once when the draft being saved is refused', async () => {
  await press('ArrowRight');
  sent.length = 0;
  saveButton().click();
  await settle();
  refuse(sent[0]!.seq, LedRequestError.LedTestRunning);
  refuse(sent[1]!.seq, LedRequestError.NotHeld);
  await settle();

  expect(toast.error).toHaveBeenCalledExactlyOnceWith(
    'Brightness not saved: the LED test is running'
  );
  expect(saveButton()).toBeEnabled();
});

const seqOf = (type: LocalToHubMessagePayload) => sent.findLast((m) => m.type === type)!.seq;
const button = (name: RegExp) => screen.getByRole('button', { name });

function end(layer: LedOverrideLayer, reason: LedOverrideEnd, seq: number, owner = 1) {
  dispatchLedNotice({ kind: 'ended', layer, reason, owner, seq });
}

it('is saved only once the hub says so', async () => {
  await press('ArrowRight');
  saveButton().click();
  await settle();
  expect(saveButton()).toBeDisabled();
  expect(toast.success).not.toHaveBeenCalled();

  end(
    LedOverrideLayer.Draft,
    LedOverrideEnd.Committed,
    seqOf(LocalToHubMessagePayload.LedCommitDraftMessage)
  );
  await settle();
  expect(toast.success).toHaveBeenCalledExactlyOnceWith('Brightness saved');
  expect(screen.queryByText(/Unsaved/)).toBeNull();
  await vi.advanceTimersByTimeAsync(10_000);
  expect(toast.error).not.toHaveBeenCalled();
});

it('keeps the edits when the hub fails to save them or does not answer', async () => {
  await press('ArrowRight');
  saveButton().click();
  await settle();
  refuse(seqOf(LocalToHubMessagePayload.LedCommitDraftMessage), LedRequestError.SaveFailed);
  await settle();
  expect(toast.error).toHaveBeenLastCalledWith('Brightness not saved: the hub could not save it');
  expect(saveButton()).toBeEnabled();

  saveButton().click();
  await vi.advanceTimersByTimeAsync(5000);
  expect(toast.error).toHaveBeenLastCalledWith(
    'No answer from the hub; the brightness may not be saved'
  );
  expect(saveButton()).toBeEnabled();

  // A late answer still counts
  end(
    LedOverrideLayer.Draft,
    LedOverrideEnd.Committed,
    seqOf(LocalToHubMessagePayload.LedCommitDraftMessage)
  );
  await settle();
  expect(saveButton()).toBeDisabled();
});

it.each([
  [LedOverrideEnd.Expired, /reverted to the saved values/],
  [LedOverrideEnd.Replaced, /Another portal is adjusting the brightness/],
  [LedOverrideEnd.LedTest, /The LED test took over/],
])('drops the edits when the hub ends the draft (%i)', async (reason, note) => {
  await press('ArrowRight');
  const seq = seqOf(LocalToHubMessagePayload.LedDraftMessage);

  end(LedOverrideLayer.Draft, reason, seq, 2); // Another client's
  await settle();
  expect(saveButton()).toBeEnabled();

  end(LedOverrideLayer.Draft, reason, seq);
  await settle();
  expect(saveButton()).toBeDisabled();
  expect(screen.getByText(note)).toBeInTheDocument();
});

it('drops the edits on a reconnect, even one with the same client id', async () => {
  await press('ArrowRight');
  hubState.connectionEpoch++;
  await settle();
  expect(saveButton()).toBeDisabled();
  expect(screen.getByText(/unsaved brightness was dropped/)).toBeInTheDocument();
});

it('shows a mode as chosen only once the hub has saved it', async () => {
  button(/^Off$/).click();
  await settle();
  expect(button(/^Off$/)).toHaveAttribute('aria-pressed', 'false');
  expect(button(/^Critical Only$/)).toBeDisabled();
  refuse(seqOf(LocalToHubMessagePayload.LedSetModeMessage), LedRequestError.SaveFailed);
  await settle();
  expect(toast.error).toHaveBeenLastCalledWith('LED mode not saved: the hub could not save it');
  expect(button(/^All$/)).toHaveAttribute('aria-pressed', 'true');

  button(/^Off$/).click();
  await settle();
  hubState.config!.led!.mode = 'off';
  await settle();
  expect(button(/^Off$/)).toHaveAttribute('aria-pressed', 'true');
  expect(button(/^Critical Only$/)).toBeEnabled();
});

it("can stop its own preview, not another portal's", async () => {
  hubState.ledStatus = {
    showing: 'pattern',
    pattern: LedPattern.EStopped,
    display: { owner: 2, timeoutMs: 3000 },
    draft: { owner: 2, timeoutMs: 10000 },
  };
  await settle();
  expect(button(/Stop Preview/)).toBeDisabled();
  expect(screen.getByText('Another portal is previewing on the LEDs.')).toBeInTheDocument();
  expect(screen.getByText('Another portal is adjusting the brightness.')).toBeInTheDocument();

  hubState.ledStatus = { ...hubState.ledStatus, display: { owner: 1, timeoutMs: 3000 } };
  await settle();
  button(/Stop Preview/).click();
  await settle();
  expect(types()).toEqual([LocalToHubMessagePayload.LedOverrideStopMessage]);
});

it('says nothing when a preview it stops has just ended by itself', async () => {
  button(/^E-Stop$/).click();
  hubState.ledStatus = {
    showing: 'pattern',
    pattern: LedPattern.EStopped,
    display: { owner: 1, timeoutMs: 3000 },
    draft: null,
  };
  await settle();
  button(/Stop Preview/).click();
  await settle();
  refuse(seqOf(LocalToHubMessagePayload.LedOverrideStopMessage), LedRequestError.NotHeld);
  await settle();
  expect(toast.error).not.toHaveBeenCalled();
});

it('hands the LEDs back when it is closed', async () => {
  await press('ArrowRight');
  sent.length = 0;
  cleanup();
  expect(types()).toEqual([
    LocalToHubMessagePayload.LedOverrideStopMessage,
    LocalToHubMessagePayload.LedOverrideStopMessage,
  ]);
});

it('retains a late committed Normal value when saving a subsequent Critical edit', async () => {
  await press('ArrowRight');
  saveButton().click();
  const seq = seqOf(LocalToHubMessagePayload.LedCommitDraftMessage);
  const normal = sent.findLast((m) => m.normal !== undefined)!.normal;
  expect(normal).not.toBe(5140);
  await vi.advanceTimersByTimeAsync(5100);
  await press('ArrowRight', /^Critical/);
  end(LedOverrideLayer.Draft, LedOverrideEnd.Committed, seq);
  await settle();
  expect(sent.findLast((m) => m.normal !== undefined)!.normal).toBe(normal);
  saveButton().click();
  await settle();
  expect(sent.findLast((m) => m.normal !== undefined)!.normal).toBe(normal);
});

it('ignores an older ending after a new preview starts', async () => {
  button(/^E-Stop$/).click();
  const seq = seqOf(LocalToHubMessagePayload.LedPreviewPatternMessage);
  button(/^Connected$/).click();
  end(LedOverrideLayer.Display, LedOverrideEnd.Expired, seq);
  await settle();
  expect(screen.queryByText('Your preview ended.')).toBeNull();
  end(
    LedOverrideLayer.Display,
    LedOverrideEnd.Expired,
    seqOf(LocalToHubMessagePayload.LedPreviewPatternMessage)
  );
  await settle();
  expect(screen.getByText('Your preview ended.')).toBeInTheDocument();
});

it('shows the held draft until the next draft incorporates new saved settings', async () => {
  await press('ArrowRight', /^Critical/);
  hubState.ledStatus = {
    showing: 'live',
    pattern: LedPattern.Connected,
    draft: { owner: 1, timeoutMs: 10000 },
    display: null,
  };
  hubState.config!.led!.rgb.normal = 12000;
  await settle();
  const slider = screen.getByRole('slider', { name: /^Normal/ });
  expect(slider).toHaveAttribute('aria-valuenow', '78');
  await press('ArrowRight', /^Critical/);
  expect(slider).toHaveAttribute('aria-valuenow', '183');
  expect(sent.findLast((m) => m.normal !== undefined)!.normal).toBe(12000);
});

it('distinguishes a real E-Stop from a preview while a draft is held', async () => {
  await press('ArrowRight');
  hubState.ledStatus = {
    showing: 'live',
    pattern: LedPattern.EStopped,
    draft: { owner: 1, timeoutMs: 10000 },
    display: null,
  };
  await settle();
  expect(screen.getByText(/uses saved brightness/)).toBeInTheDocument();
  hubState.ledStatus.showing = 'pattern';
  await settle();
  expect(screen.queryByText(/uses saved brightness/)).toBeNull();
});
