<script lang="ts">
  import { WebSocketClient } from '#lib/WebSocketClient.js';
  import ConnectionBanner from '#lib/components/ConnectionBanner.svelte';
  import Header from '#lib/components/Layout/Header.svelte';
  import Landing from '#lib/views/Landing.svelte';
  import Guided from '#lib/views/Guided.svelte';
  import Advanced from '#lib/views/Advanced.svelte';
  import Success from '#lib/views/Success.svelte';
  import { DialogManager } from '@openshock/svelte-core/components/dialog-manager';
  import { Toaster } from '@openshock/svelte-core/components/ui/sonner';
  import { initializeColorScheme } from '@openshock/svelte-core/state/color-scheme-state.svelte.js';
  import { ViewModeStore } from '#lib/stores/index.js';
  import { closePortal } from '#lib/portalClose.js';
  import { fetchBoardInfo } from '#lib/api.js';
  import { onMount } from 'svelte';

  onMount(() => {
    initializeColorScheme();
    fetchBoardInfo();
    WebSocketClient.Instance.Connect();
  });

  let showSuccess = $state(false);

  async function finish(): Promise<boolean> {
    const closed = await closePortal();
    // The hub is about to go away on purpose, so don't report that as a lost connection
    if (closed) WebSocketClient.Instance.Disconnect();
    return closed;
  }
</script>

<Toaster position="top-center" />
<DialogManager />

{#if showSuccess}
  <Success onClose={finish} />
{:else}
  <div class="flex min-h-svh flex-col">
    {#if $ViewModeStore === 'landing'}
      <Landing />
    {:else}
      <Header />
      {#if $ViewModeStore === 'advanced'}
        <Advanced />
      {:else}
        <Guided onComplete={() => (showSuccess = true)} />
      {/if}
    {/if}
    <ConnectionBanner />
  </div>
{/if}
