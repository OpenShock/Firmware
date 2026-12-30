<script lang="ts">
  import { WebSocketClient } from '#lib/WebSocketClient.js';
  import ConnectionBanner from '#lib/components/ConnectionBanner.svelte';
  import Header from '#lib/components/Layout/Header.svelte';
  import Landing from '#lib/views/Landing.svelte';
  import Guided from '#lib/views/Guided.svelte';
  import Advanced, { type AdvancedSection } from '#lib/views/Advanced.svelte';
  import Success from '#lib/views/Success.svelte';
  import { DialogManager } from '@openshock/svelte-core/components/dialog-manager';
  import { Toaster } from '@openshock/svelte-core/components/ui/sonner';
  import { initializeColorScheme } from '@openshock/svelte-core/state/color-scheme-state.svelte.js';
  import { hubState, ViewModeStore } from '#lib/stores/index.js';
  import { fetchBoardInfo } from '#lib/api.js';
  import { onMount } from 'svelte';

  onMount(() => {
    initializeColorScheme();
    WebSocketClient.Instance.Connect();
  });

  let showSuccess = $state(false);
  let advancedSection = $state<AdvancedSection>('menu');

  function openHardwareSettings() {
    advancedSection = 'hardware';
    ViewModeStore.set('advanced');
    showSuccess = false;
  }

  // With the first connection, and again with later ones until it worked
  let boardInfoLoaded = false;
  $effect(() => {
    if (!hubState.connected || boardInfoLoaded) return;
    fetchBoardInfo().then((loaded) => (boardInfoLoaded ||= loaded));
  });
</script>

<Toaster position="top-center" />
<DialogManager />

{#if showSuccess}
  <Success onFixHardware={openHardwareSettings} />
{:else}
  <div class="flex min-h-svh flex-col">
    {#if $ViewModeStore === 'landing'}
      <Landing />
    {:else}
      <Header />
      {#if $ViewModeStore === 'advanced'}
        <Advanced activeSection={advancedSection} />
      {:else}
        <Guided onComplete={() => (showSuccess = true)} />
      {/if}
    {/if}
    <ConnectionBanner />
  </div>
{/if}
