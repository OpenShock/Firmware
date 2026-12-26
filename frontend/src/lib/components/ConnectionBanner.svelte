<script lang="ts">
  import { hubState } from '#lib/stores/index.js';
  import LoaderCircle from '@lucide/svelte/icons/loader-circle';
  import TriangleAlert from '@lucide/svelte/icons/triangle-alert';
  import { Button } from '@openshock/svelte-core/components/ui/button';

  interface Props {
    onReload?: () => void;
  }

  let { onReload = () => window.location.reload() }: Props = $props();
</script>

{#if hubState.connection === 'incompatible'}
  <div class="bg-background sticky bottom-0 z-40 border-t" role="alert">
    <div class="bg-destructive/10 flex items-center justify-center gap-3 p-3">
      <TriangleAlert class="text-destructive h-5 w-5 shrink-0" />
      <div class="max-w-xl">
        <p class="text-sm font-medium">Reload this page to continue</p>
        <p class="text-muted-foreground text-xs">
          The hub now runs a different firmware version than this page was made for. If this message
          comes back after reloading, the update did not finish: install it again.
        </p>
      </div>
      <Button size="sm" onclick={onReload}>Reload</Button>
    </div>
  </div>
{:else if hubState.connection === 'lost'}
  <div class="bg-background sticky bottom-0 z-40 border-t" role="status">
    <div class="bg-warning/10 flex items-center justify-center gap-3 p-3">
      <LoaderCircle class="text-warning h-5 w-5 shrink-0 animate-spin" />
      <div class="max-w-xl">
        <p class="text-sm font-medium">Reconnecting to the hub…</p>
        <p class="text-muted-foreground text-xs">
          What you see here may be out of date. Check that you are still connected to the hub's
          WiFi, and close other tabs with this page.
        </p>
      </div>
    </div>
  </div>
{/if}
