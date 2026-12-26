<script lang="ts">
  import CircleCheck from '@lucide/svelte/icons/circle-check';
  import { Button } from '@openshock/svelte-core/components/ui/button';
  import { onMount } from 'svelte';

  interface Props {
    /** Resolves to whether the hub confirmed that it will close the portal. */
    onClose: () => Promise<boolean>;
  }

  let { onClose }: Props = $props();

  let failed = $state(false);

  async function close() {
    failed = false;
    failed = !(await onClose());
  }

  onMount(() => {
    const timer = setTimeout(close, 3000);
    return () => clearTimeout(timer);
  });
</script>

<div class="bg-background fixed inset-0 z-50 flex flex-col items-center justify-center gap-6 p-8">
  <div class="flex flex-col items-center gap-4 text-center">
    <CircleCheck class="text-success h-20 w-20" />
    <h1 class="text-2xl font-bold">Setup Complete!</h1>
    <p class="text-muted-foreground text-sm">
      Your OpenShock hub is configured and connected to your account.
    </p>
    {#if failed}
      <p class="text-muted-foreground max-w-sm text-sm" role="alert">
        The hub did not confirm that the portal will close. If you are still connected to the hub's
        WiFi, try again.
      </p>
      <Button variant="outline" onclick={close}>Try again</Button>
    {:else}
      <p class="text-muted-foreground text-sm">This portal will close shortly.</p>
    {/if}
  </div>
</div>
