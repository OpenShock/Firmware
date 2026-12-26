<script lang="ts">
  import { closePortal, type ClosePortalResult } from '#lib/portalClose.js';
  import { WebSocketClient } from '#lib/WebSocketClient.js';
  import { CircleCheck } from '@lucide/svelte';
  import { Button } from '@openshock/svelte-core/components/ui/button';
  import { onMount } from 'svelte';

  interface Props {
    /** Leaves this view for the hardware settings. */
    onFixHardware: () => void;
  }

  let { onFixHardware }: Props = $props();

  const CLOSE_DELAY_MS = 3000;

  let result = $state<ClosePortalResult | null>(null);

  async function close() {
    result = null;
    result = await closePortal();
    // The hub is about to drop the connection; that is no outage to report
    if (result === 'closing') WebSocketClient.Instance.Disconnect();
  }

  onMount(() => {
    const timer = setTimeout(close, CLOSE_DELAY_MS);
    return () => clearTimeout(timer);
  });
</script>

<div class="bg-background fixed inset-0 z-50 flex flex-col items-center justify-center gap-6 p-8">
  <div class="flex flex-col items-center gap-4 text-center">
    <CircleCheck class="text-success h-20 w-20" />
    <h1 class="text-2xl font-bold">
      {result === 'rf-unavailable' ? 'Almost Done' : 'Setup Complete!'}
    </h1>
    <p class="text-muted-foreground text-sm">
      Your OpenShock hub is configured and connected to your account.
    </p>
    <div role="status" class="flex max-w-sm flex-col items-center gap-3 text-sm">
      {#if result === 'rf-unavailable'}
        <p class="text-warning">
          The hub's radio transmitter is not working, so it can't control shockers and this portal
          stays open. Check the RF transmit pin in the hardware settings, then try again.
        </p>
        <Button onclick={onFixHardware}>Hardware settings</Button>
      {:else if result === 'always-enabled'}
        <p>This portal is set to stay open. You can close this tab.</p>
      {:else if result === 'refused'}
        <p class="text-warning">The hub could not close this portal.</p>
      {:else if result === 'unreachable'}
        <p class="text-warning">
          The hub did not answer. The portal may have closed already; if its WiFi network is still
          there, join it and try again.
        </p>
      {:else}
        <p class="text-muted-foreground">This portal will close shortly.</p>
      {/if}
      {#if result !== null && result !== 'closing' && result !== 'always-enabled'}
        <Button variant="outline" onclick={close}>Try again</Button>
      {/if}
    </div>
  </div>
</div>
