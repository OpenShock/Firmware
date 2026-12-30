<script lang="ts">
  import { hubState } from '#lib/stores/index.js';
  import { LoaderCircle, TriangleAlert } from '@lucide/svelte';
  import { Button } from '@openshock/svelte-core/components/ui/button';

  interface Props {
    onReload?: () => void;
  }

  let { onReload = () => window.location.reload() }: Props = $props();
</script>

<!-- Always present, so screen readers announce what appears in it -->
<div role="status" class="sticky bottom-0 z-40 mt-auto">
  {#if hubState.incompatible || hubState.handshakeRefused}
    <div
      class="border-warning/30 bg-background flex flex-wrap items-center justify-center gap-3 border-t p-3"
    >
      <TriangleAlert class="text-warning h-5 w-5 shrink-0" />
      <p class="max-w-xl min-w-0 flex-1 text-sm">
        {#if hubState.incompatible}
          <strong>This page and the hub's firmware don't match.</strong>
          Reload the page to use the current firmware.
        {:else}
          <strong>The hub is reachable but the connection failed.</strong>
          Close other portal tabs. If the hub was updated, reload this page.
        {/if}
      </p>
      <Button size="sm" onclick={onReload}>Reload</Button>
    </div>
  {:else if !hubState.connected}
    <div
      class="border-warning/30 bg-background flex items-center justify-center gap-3 border-t p-3"
    >
      <LoaderCircle class="text-warning h-5 w-5 shrink-0 animate-spin" />
      {#if hubState.connectionEpoch === 0}
        <p class="text-sm">Connecting to the hub&hellip;</p>
      {:else}
        <p class="text-sm">
          <strong>Reconnecting to the hub&hellip;</strong>
          What you see may be out of date. Check that this device is still on the hub's WiFi network.
        </p>
      {/if}
    </div>
  {/if}
</div>
