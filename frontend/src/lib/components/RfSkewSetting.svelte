<script lang="ts">
  import { rfSkew, validRfSkew } from '#lib/api.js';
  import { Button } from '@openshock/svelte-core/components/ui/button';
  import { Input } from '@openshock/svelte-core/components/ui/input';
  import { onMount } from 'svelte';

  let saved = $state<number | null>(null);
  let draft = $state<number | undefined>();
  let busy = $state(true);

  async function update(value?: number) {
    busy = true;
    const result = await rfSkew(value);
    if (result !== null) saved = draft = result;
    busy = false;
  }

  onMount(() => {
    void update();
  });

  function save(event: SubmitEvent) {
    event.preventDefault();
    if (!busy && saved !== null && validRfSkew(draft) && draft !== saved) void update(draft);
  }
</script>

<div class="rounded-lg border p-4">
  <h2 class="text-sm font-medium">RF timing skew</h2>
  <p class="text-muted-foreground mt-1 mb-3 text-xs">
    Adjusts pulse lengths for all RF protocols. Leave this at 0 unless reception is unreliable.
    Changes apply to new transmissions and survive restarts.
  </p>
  {#if saved === null}
    {#if busy}
      <p role="status" class="text-muted-foreground text-sm">Loading RF timing…</p>
    {:else}
      <Button variant="outline" onclick={() => update()}>Retry loading RF timing</Button>
    {/if}
  {:else}
    <form onsubmit={save}>
      <label class="text-sm" for="rf-skew">Offset (µs)</label>
      <div class="mt-1 flex flex-wrap items-center gap-2">
        <Input
          id="rf-skew"
          type="number"
          class="w-28"
          min={-100}
          max={100}
          step={1}
          required
          disabled={busy}
          bind:value={draft}
          aria-describedby="rf-skew-help"
        />
        <Button type="submit" disabled={busy || !validRfSkew(draft) || saved === draft}>
          {busy ? 'Saving…' : 'Save'}
        </Button>
        <Button
          type="button"
          variant="outline"
          disabled={busy || draft === 0}
          onclick={() => (draft = 0)}
        >
          Reset to 0
        </Button>
      </div>
      <p id="rf-skew-help" class="text-muted-foreground mt-2 text-xs" aria-live="polite">
        Saved: {saved} µs. Enter a whole number from −100 to 100.
      </p>
    </form>
  {/if}
</div>
