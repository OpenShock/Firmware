<script lang="ts">
  import ColorWheel from '#lib/components/ColorWheel.svelte';
  import LabeledSlider from '#lib/components/LabeledSlider.svelte';
  import SectionHeader from '#lib/components/SectionHeader.svelte';
  import { LedOverrideEnd } from '#lib/_fbs/open-shock/serialization/local/led-override-end.js';
  import { LedRequestError } from '#lib/_fbs/open-shock/serialization/local/led-request-error.js';
  import {
    commitLedDraft,
    isCurrentDraft,
    isCurrentDisplay,
    LedOverrideLayer,
    LedPattern,
    LedSignal,
    LedTarget,
    onLedNotice,
    previewLedColor,
    previewLedPattern,
    setLedDraft,
    setLedMode,
    stopLedOverride,
    type LedDraft,
  } from '#lib/ledControl.js';
  import type { LedConfig, LedMode } from '#lib/mappers/ConfigMapper.js';
  import type { LedNotice } from '#lib/mappers/LedStatusMapper.js';
  import { hexToRgb, type Rgb } from '#lib/utils/color.js';
  import { hubState } from '#lib/stores/index.js';
  import { Button } from '@openshock/svelte-core/components/ui/button';
  import { Label } from '@openshock/svelte-core/components/ui/label';
  import { Info, LoaderCircle, TriangleAlert } from '@lucide/svelte';
  import { onDestroy } from 'svelte';
  import { SvelteSet } from 'svelte/reactivity';
  import { toast } from 'svelte-sonner';

  type LedType = 'mono' | 'rgb';
  type SignalName = 'critical' | 'normal';

  const modes: { value: LedMode; label: string; description: string }[] = [
    { value: 'all', label: 'All', description: 'Show every state.' },
    {
      value: 'critical',
      label: 'Critical Only',
      description: 'Dark during normal operation; only an E-Stop or a critical error lights up.',
    },
    { value: 'off', label: 'Off', description: 'Always dark, even for an E-Stop or an error.' },
  ];

  const patterns: { value: LedPattern; label: string }[] = [
    { value: LedPattern.Connected, label: 'Connected' },
    { value: LedPattern.NoBackend, label: 'No Server' },
    { value: LedPattern.WifiDisconnected, label: 'WiFi Disconnected' },
    { value: LedPattern.WifiScanning, label: 'WiFi Scanning' },
    { value: LedPattern.EStopped, label: 'E-Stop' },
    { value: LedPattern.EStopClearing, label: 'E-Stop Clearing' },
    { value: LedPattern.EStopAwaitingRelease, label: 'E-Stop Release' },
    { value: LedPattern.CriticalError, label: 'Critical Error' },
  ];
  const patternLabel = (p: LedPattern) => patterns.find((x) => x.value === p)?.label ?? 'Unknown';

  const ledTypes: { type: LedType; label: string; target: LedTarget }[] = [
    { type: 'mono', label: 'Built-in LED', target: LedTarget.Mono },
    { type: 'rgb', label: 'RGB LED', target: LedTarget.Rgb },
  ];

  const signals: {
    signal: SignalName;
    fbs: LedSignal;
    label: string;
    description: string;
    color: string;
  }[] = [
    {
      signal: 'critical',
      fbs: LedSignal.Critical,
      label: 'Critical',
      description: 'E-Stop and errors',
      color: 'ff0000',
    },
    {
      signal: 'normal',
      fbs: LedSignal.Normal,
      label: 'Normal',
      description: 'Everything else',
      color: '00ff00',
    },
  ];

  const requestErrors: Record<LedRequestError, string> = {
    [LedRequestError.NoLed]: 'this board has no such LED',
    [LedRequestError.LedTestRunning]: 'the LED test is running',
    [LedRequestError.NotHeld]: 'the hub no longer holds it',
    [LedRequestError.SaveFailed]: 'the hub could not save it',
    [LedRequestError.InvalidValue]: 'the hub did not understand the request',
  };

  // How long to wait for the hub to answer a save before saying so. Only an error message hangs on this; what the UI
  // shows always follows the hub.
  const ANSWER_TIMEOUT_MS = 5000;

  // The three sources: `led` is the hub's saved settings (only the hub changes it), `edits` this portal's unsaved
  // brightness, `status` what the hub says the LEDs show and who holds an override. The hub times every override;
  // the countdowns here are only a display of its timeout, and nothing ends on a timer of this page's.
  let led = $derived(hubState.config?.led);
  let status = $derived(hubState.ledStatus);
  let clientId = $derived(hubState.clientId);

  // Brightness is stored as 16 bits (0-65535); the sliders move in tenths of a percent, finer than the RGB LED's
  // 10-bit output is anyway, and an untouched value keeps its exact 16 bits
  const SLIDER_MAX = 1000;
  const toSlider = (b: number) => Math.round((b * SLIDER_MAX) / 65535);
  const fromSlider = (v: number) => Math.round((v * 65535) / SLIDER_MAX);
  const percentText = (b: number) => `${((b * 100) / 65535).toFixed(1)}%`;

  type SettingKey = `${LedType}${'Critical' | 'Normal'}`;
  const settingKey = (type: LedType, signal: SignalName): SettingKey =>
    `${type}${signal === 'critical' ? 'Critical' : 'Normal'}`;

  let edits = $state<Partial<Record<SettingKey, number>>>({});
  let dirty = $derived(Object.keys(edits).length > 0);
  let color = $state('ff0000');

  // Requests waiting on the hub's answer, by seq. A commit the hub did not answer in time is kept as `unanswered`: it
  // no longer blocks the controls, but a late answer is still matched to it.
  let commit = $state<{
    seq: number;
    baseline: LedConfig;
    saved: Partial<Record<SettingKey, number>>;
    unanswered?: boolean;
  } | null>(null);
  let pendingMode = $state<{ seq: number; mode: LedMode } | null>(null);
  let saving = $derived(commit !== null && !commit.unanswered);

  // When this portal last sent each override, for the countdowns
  let draftSentAt = $state(0);
  let displaySentAt = $state(0);

  // Overrides this portal asked for since it last released them. `status` says who holds what, but trails a request
  // by a round trip, so releasing goes by these as well.
  let draftRequested = false;
  let displayRequested = false;
  // Stops sent to release: the hub answers "not held" when there was nothing left to release, which is not an error
  const releaseSeqs = new SvelteSet<number>();

  // Whether the color preview last asked for came from the color wheel (the sliders preview colors too)
  let wheelPreview = $state(false);

  // A short message about something the hub did on its own (a revert, another portal taking over)
  let note = $state<{ text: string; tone: 'info' | 'warning' } | null>(null);
  let noteTimer: ReturnType<typeof setTimeout> | null = null;
  function showNote(text: string, tone: 'info' | 'warning' = 'info') {
    note = { text, tone };
    if (noteTimer) clearTimeout(noteTimer);
    noteTimer = setTimeout(() => (note = null), 6000);
  }

  const mine = (o: { owner: number } | null | undefined) =>
    o != null && clientId !== null && o.owner === clientId;
  let myDraft = $derived(mine(status?.draft));
  let myDisplay = $derived(mine(status?.display));
  let otherDraft = $derived(status?.draft != null && !myDraft);
  let otherDisplay = $derived(status?.display != null && !myDisplay);

  // Ticks only while a countdown shows
  let now = $state(Date.now());
  $effect(() => {
    if (!myDraft && !myDisplay) return;
    now = Date.now();
    const id = setInterval(() => (now = Date.now()), 200);
    return () => clearInterval(id);
  });
  const remaining = (sentAt: number, timeoutMs: number) =>
    Math.max(0, Math.ceil((sentAt + timeoutMs - now) / 1000));
  let draftSeconds = $derived(
    myDraft && status?.draft ? remaining(draftSentAt, status.draft.timeoutMs) : null
  );
  let draftFraction = $derived(
    myDraft && status?.draft
      ? Math.max(
          0,
          Math.min(1, (draftSentAt + status.draft.timeoutMs - now) / status.draft.timeoutMs)
        )
      : 0
  );
  let displaySeconds = $derived(
    myDisplay && status?.display ? remaining(displaySentAt, status.display.timeoutMs) : null
  );

  // A reconnect is a new client: the hub dropped the old one's overrides, and its answers won't come.
  // Tracked by epoch, since the hub can hand the reconnect the same clientId.
  let lastEpoch: number | null = null;
  $effect(() => {
    const epoch = hubState.connectionEpoch;
    if (lastEpoch !== null && epoch !== lastEpoch) {
      if (Object.keys(edits).length > 0)
        showNote('Reconnected: unsaved brightness was dropped.', 'warning');
      edits = {};
      commit = null;
      pendingMode = null;
      draftRequested = false;
      displayRequested = false;
      releaseSeqs.clear();
    }
    lastEpoch = epoch;
  });

  // The mode is saved when the hub's settings say so
  $effect(() => {
    if (pendingMode && led?.mode === pendingMode.mode) pendingMode = null;
  });

  // The hub holds both signals together. A settings event alone does not change that draft.
  let sentDraft = $state.raw<LedDraft>({});
  function sendDraft(): boolean {
    const draft: LedDraft = {};
    for (const { type } of presentTypes) {
      draft[type] = { critical: brightness(type, 'critical'), normal: brightness(type, 'normal') };
    }
    if (!setLedDraft(draft)) return false;
    sentDraft = draft;
    return true;
  }

  function handleNotice(n: LedNotice) {
    if (n.owner !== clientId) return;

    if (n.kind === 'failed') {
      if (releaseSeqs.delete(n.seq) && n.error === LedRequestError.NotHeld) return;
      const why = requestErrors[n.error] ?? 'unknown error';
      if (commit?.seq === n.seq) {
        commit = null;
        toast.error(`Brightness not saved: ${why}`);
      } else if (commit && isCurrentDraft(n.seq)) {
        // The draft being saved was refused, so the save fails with "not held" next; this is the actual reason
        releaseSeqs.add(commit.seq);
        commit = null;
        toast.error(`Brightness not saved: ${why}`);
      } else if (pendingMode?.seq === n.seq) {
        pendingMode = null;
        toast.error(`LED mode not saved: ${why}`);
      } else {
        rateLimitedError(`LED preview failed: ${why}`);
      }
      return;
    }

    releaseSeqs.delete(n.seq);

    if (n.layer === LedOverrideLayer.Draft) {
      if (n.reason !== LedOverrideEnd.Committed && !isCurrentDraft(n.seq)) return;
      switch (n.reason) {
        case LedOverrideEnd.Committed: {
          if (commit?.seq !== n.seq) return;
          const { saved, baseline } = commit;
          // Committed can precede the settings event. Preserve confirmed edits when building
          // the next pair, without overwriting settings received since the request.
          if (led && led === baseline) {
            for (const { type } of presentTypes) {
              for (const { signal } of signals) {
                const value = saved[settingKey(type, signal)];
                if (value !== undefined) led[type][signal] = value;
              }
            }
          }
          commit = null;
          // Keep anything moved while the save was in flight; it goes back out as a new draft
          for (const [key, value] of Object.entries(saved) as [SettingKey, number][]) {
            if (edits[key] === value) delete edits[key];
          }
          if (Object.keys(edits).length > 0 && sendDraft()) {
            draftRequested = true;
            draftSentAt = Date.now();
          }
          toast.success('Brightness saved');
          break;
        }
        case LedOverrideEnd.Expired: {
          const seconds = Math.round((status?.draft?.timeoutMs ?? 10000) / 1000);
          if (Object.keys(edits).length > 0)
            showNote(
              `No changes for ${seconds}s: brightness reverted to the saved values.`,
              'warning'
            );
          edits = {};
          break;
        }
        case LedOverrideEnd.Replaced:
          edits = {};
          showNote(
            'Another portal is adjusting the brightness; your unsaved changes were dropped.',
            'warning'
          );
          break;
        case LedOverrideEnd.LedTest:
          edits = {};
          showNote('The LED test took over the LEDs; unsaved brightness was dropped.', 'warning');
          break;
        default:
          break;
      }
      return;
    }

    if (!isCurrentDisplay(n.seq)) return;
    switch (n.reason) {
      case LedOverrideEnd.Expired:
        showNote('Your preview ended.');
        break;
      case LedOverrideEnd.Replaced:
        showNote('Another portal started a preview.', 'warning');
        break;
      case LedOverrideEnd.LedTest:
        showNote('The LED test took over the LEDs.', 'warning');
        break;
      default:
        break;
    }
  }

  const unsubscribe = onLedNotice(handleNotice);

  // Stops an override this portal holds or has asked for; the stop also drops a request still waiting on the rate
  // limit. A request the hub has not reported yet is released too, so its answer may be "not held".
  function releaseOverride(layer: LedOverrideLayer) {
    const isDraft = layer === LedOverrideLayer.Draft;
    if (!(isDraft ? myDraft || draftRequested : myDisplay || displayRequested)) return;
    if (isDraft) draftRequested = false;
    else displayRequested = false;
    const seq = stopLedOverride(layer);
    if (seq !== null) releaseSeqs.add(seq);
  }

  // Hand the LEDs back when leaving the section rather than waiting for the hub to time them out
  onDestroy(() => {
    unsubscribe();
    if (noteTimer) clearTimeout(noteTimer);
    for (const id of answerTimers) clearTimeout(id);
    answerTimers.clear();
    releaseOverride(LedOverrideLayer.Display);
    releaseOverride(LedOverrideLayer.Draft);
  });

  // One toast per message every few seconds: a dragged control can fail many times a second
  let lastError = { text: '', at: 0 };
  function rateLimitedError(text: string) {
    const t = Date.now();
    if (text === lastError.text && t - lastError.at < 3000) return;
    lastError = { text, at: t };
    toast.error(text);
  }

  function notConnected() {
    rateLimitedError('Not connected to the hub');
  }

  function brightness(type: LedType, signal: SignalName): number {
    return edits[settingKey(type, signal)] ?? led?.[type][signal] ?? 0;
  }

  // Fails a request with an error if the hub doesn't answer in time, and gives its controls back through `giveUp`
  const answerTimers = new SvelteSet<ReturnType<typeof setTimeout>>();
  function expectAnswer(isPending: () => boolean, what: string, giveUp: () => void) {
    const id = setTimeout(() => {
      answerTimers.delete(id);
      if (!isPending()) return;
      toast.error(`No answer from the hub; ${what} may not be saved`);
      giveUp();
    }, ANSWER_TIMEOUT_MS);
    answerTimers.add(id);
  }

  function chooseMode(mode: LedMode) {
    if (!led || pendingMode || mode === led.mode) return;
    const seq = setLedMode(mode);
    if (seq === null) return notConnected();
    pendingMode = { seq, mode };
    expectAnswer(
      () => pendingMode?.seq === seq,
      'the LED mode',
      () => (pendingMode = null)
    );
  }

  // A live critical state takes priority over both the draft and the slider preview.
  function onBrightnessChange(type: LedType, signal: SignalName, sliderValue: number) {
    const value = fromSlider(sliderValue);
    const key = settingKey(type, signal);
    // Compared as slider positions: the saved 16 bits are finer than the slider and rarely survive the round trip
    if (led && sliderValue === toSlider(led[type][signal])) {
      delete edits[key];
    } else {
      edits[key] = value;
    }

    if (Object.keys(edits).length === 0) {
      releaseOverride(LedOverrideLayer.Draft); // Back at the saved values: nothing to hold
    } else if (!sendDraft()) {
      return notConnected();
    } else {
      draftRequested = true;
    }
    draftSentAt = Date.now();

    const s = signals.find((x) => x.signal === signal)!;
    const target = ledTypes.find((t) => t.type === type)!.target;
    if (previewLedColor({ color: hexToRgb(s.color), target, signal: s.fbs })) {
      displayRequested = true;
      wheelPreview = false;
      displaySentAt = Date.now();
    }
  }

  function saveBrightness() {
    if (!led || !dirty || saving) return;
    // The hub may not hold the edits as a draft: it refuses them during an LED test, for one
    if (!sendDraft()) return notConnected();
    draftRequested = true;
    draftSentAt = Date.now();
    const seq = commitLedDraft();
    if (seq === null) return notConnected();
    commit = { seq, baseline: led, saved: { ...edits } };
    expectAnswer(
      () => commit?.seq === seq && !commit.unanswered,
      'the brightness',
      () => {
        if (commit?.seq === seq) commit.unanswered = true;
      }
    );
  }

  function discardBrightness() {
    edits = {};
    releaseOverride(LedOverrideLayer.Draft);
    releaseOverride(LedOverrideLayer.Display);
  }

  function previewPattern(pattern: LedPattern) {
    if (previewLedPattern(pattern) === null) return notConnected();
    displayRequested = true;
    wheelPreview = false;
    displaySentAt = Date.now();
  }

  function onColorChange(value: Rgb) {
    if (!previewLedColor({ color: value })) return notConnected();
    displayRequested = true;
    wheelPreview = true;
    displaySentAt = Date.now();
  }

  function stopPreview() {
    displayRequested = false;
    const seq = stopLedOverride(LedOverrideLayer.Display);
    if (seq === null) return notConnected();
    releaseSeqs.add(seq); // It may have ended by itself just now
  }

  let presentTypes = $derived(led ? ledTypes.filter((t) => led[t.type].present) : []);

  let liveCritical = $derived(
    status?.showing === 'live' &&
      [
        LedPattern.EStopped,
        LedPattern.EStopClearing,
        LedPattern.EStopAwaitingRelease,
        LedPattern.CriticalError,
      ].includes(status.pattern)
  );

  let showingText = $derived.by(() => {
    if (!status) return null;
    switch (status.showing) {
      case 'live':
        return `${patternLabel(status.pattern)} (the hub's state)`;
      case 'hidden':
        return `Nothing: the mode hides "${patternLabel(status.pattern)}"`;
      case 'pattern':
        return `Preview of "${patternLabel(status.pattern)}"`;
      case 'color':
        return 'Preview of a solid color';
      case 'test':
        return 'The LED test (serial console)';
    }
  });
</script>

<div class="flex flex-col gap-4">
  <SectionHeader title="Status LEDs" description="What the LEDs show, and how bright they are." />

  {#if !led}
    <p class="text-muted-foreground text-sm">Loading...</p>
  {:else if presentTypes.length === 0}
    <p class="text-muted-foreground text-sm">This board has no status LED.</p>
  {:else}
    {#if showingText}
      <div class="flex flex-col gap-1 rounded-lg border p-3" aria-live="polite">
        <p class="text-sm">
          <span class="text-muted-foreground">LEDs now show:</span>
          <span class="font-medium">{showingText}</span>
        </p>
        {#if myDisplay && displaySeconds !== null}
          <p class="text-muted-foreground text-xs">
            Your preview ends in {displaySeconds}s unless you keep interacting.
          </p>
        {:else if otherDisplay}
          <p class="text-muted-foreground text-xs">Another portal is previewing on the LEDs.</p>
        {/if}
        {#if otherDraft}
          <p class="text-muted-foreground text-xs">Another portal is adjusting the brightness.</p>
        {/if}
      </div>
    {/if}

    {#if note}
      <p
        class="flex items-center gap-1.5 text-xs {note.tone === 'warning'
          ? 'text-warning'
          : 'text-muted-foreground'}"
        role="status"
      >
        {#if note.tone === 'warning'}
          <TriangleAlert class="h-3.5 w-3.5 shrink-0" />
        {:else}
          <Info class="h-3.5 w-3.5 shrink-0" />
        {/if}
        {note.text}
      </p>
    {/if}

    <div class="flex flex-col gap-2">
      <Label>Mode</Label>
      <div class="flex flex-wrap gap-2" role="group" aria-label="LED mode">
        {#each modes as mode (mode.value)}
          {@const active = led.mode === mode.value}
          {@const pending = pendingMode?.mode === mode.value}
          <Button
            size="sm"
            variant={active ? 'default' : 'outline'}
            aria-pressed={active}
            aria-busy={pending}
            disabled={pendingMode !== null}
            onclick={() => chooseMode(mode.value)}
          >
            {#if pending}<LoaderCircle class="h-3.5 w-3.5 animate-spin" />{/if}
            {mode.label}
          </Button>
        {/each}
      </div>
      <p class="text-muted-foreground text-xs">
        {modes.find((m) => m.value === led.mode)?.description}
      </p>
    </div>

    {#each presentTypes as { type, label } (type)}
      <div class="flex flex-col gap-4 rounded-lg border p-3">
        <h2 class="text-sm font-medium">{label} Brightness</h2>
        {#each signals as s (s.signal)}
          {@const value =
            (dirty && myDraft ? sentDraft[type]?.[s.signal] : undefined) ??
            brightness(type, s.signal)}
          {@const edited = edits[settingKey(type, s.signal)] !== undefined}
          {@const labelId = `led-${type}-${s.signal}-label`}
          <div class="flex flex-col gap-2">
            <div class="flex items-baseline justify-between gap-2">
              <span id={labelId} class="text-sm font-medium">
                {s.label}
                <span class="text-muted-foreground font-normal">({s.description})</span>
              </span>
              <span class="text-sm tabular-nums" aria-hidden="true">
                {#if edited}
                  <span class="text-muted-foreground text-xs">
                    saved {percentText(led[type][s.signal])} &rarr;
                  </span>
                {/if}
                {percentText(value)}
              </span>
            </div>
            <LabeledSlider
              labelledby={labelId}
              value={toSlider(value)}
              max={SLIDER_MAX}
              valuetext={percentText(value)}
              disabled={saving}
              onValueChange={(v) => onBrightnessChange(type, s.signal, v)}
            />
            {#if type === 'rgb' && value > led.rgbWarnAbove}
              <p class="text-warning flex items-center gap-1.5 text-xs">
                <TriangleAlert class="h-3.5 w-3.5 shrink-0" />
                Above {percentText(led.rgbWarnAbove)} the RGB LED is glaring and runs warm.
              </p>
            {/if}
          </div>
        {/each}
      </div>
    {/each}

    <div class="flex flex-col gap-2">
      <div class="flex gap-2">
        <Button disabled={!dirty || saving} onclick={saveBrightness}>
          {#if saving}<LoaderCircle class="h-4 w-4 animate-spin" />{/if}
          Save Brightness
        </Button>
        <Button variant="outline" disabled={!dirty || saving} onclick={discardBrightness}>
          Discard
        </Button>
      </div>
      {#if dirty && myDraft && draftSeconds !== null}
        <div class="flex flex-col gap-1" aria-live="polite">
          <p class="text-muted-foreground text-xs">
            {#if liveCritical}
              The hub uses saved brightness during an E-Stop or critical error.
            {:else if status?.showing === 'hidden'}
              The current mode hides the LEDs.
            {/if}
            Unsaved brightness expires in {draftSeconds}s unless you save or keep adjusting.
          </p>
          <div class="bg-muted h-1 w-full overflow-hidden rounded-full">
            <div
              class="bg-warning h-full transition-[width] duration-200 ease-linear"
              style:width="{draftFraction * 100}%"
            ></div>
          </div>
        </div>
      {:else if dirty && !saving}
        <p class="text-muted-foreground text-xs">Unsaved changes.</p>
      {/if}
    </div>

    <div class="flex flex-col gap-2">
      <Label>Test Patterns</Label>
      <div class="grid grid-cols-2 gap-2 sm:grid-cols-4">
        {#each patterns as pattern (pattern.value)}
          {@const active =
            myDisplay && status?.showing === 'pattern' && status.pattern === pattern.value}
          <Button
            size="sm"
            variant={active ? 'default' : 'outline'}
            aria-pressed={active}
            onclick={() => previewPattern(pattern.value)}
          >
            {pattern.label}
          </Button>
        {/each}
      </div>
    </div>

    {#if led.rgb.present}
      <div class="flex flex-col gap-2">
        <Label>Test Color</Label>
        <div class="flex items-center gap-4">
          <ColorWheel bind:color size={160} onchange={onColorChange} />
          <div class="flex flex-col gap-2">
            <span class="size-10 rounded-md border" style:background={'#' + color}></span>
            <span class="text-muted-foreground font-mono text-xs">#{color}</span>
            {#if myDisplay && status?.showing === 'color' && wheelPreview}
              <span class="text-xs font-medium">On the LED</span>
            {/if}
          </div>
        </div>
      </div>
    {/if}

    <div class="border-info/30 bg-info/10 rounded-lg border p-3">
      <p class="text-xs">
        Previews show a state's pattern whatever the mode{led.rgb.present
          ? ', or light the RGB LED in the picked color'
          : ''}, at the brightness on the sliders. A color preview ends shortly after you stop
        moving it, a pattern after a couple of its cycles. A mode change is saved as soon as the hub
        accepts it; brightness changes are only saved when you press Save Brightness.
      </p>
    </div>

    <Button variant="outline" disabled={!myDisplay} onclick={stopPreview}>Stop Preview</Button>
  {/if}
</div>
