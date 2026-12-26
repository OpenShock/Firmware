<script lang="ts">
  import { linkAccount, unlinkAccount } from '#lib/api.js';
  import SectionHeader from '#lib/components/SectionHeader.svelte';
  import { hubState } from '#lib/stores/index.js';
  import { dialog } from '@openshock/svelte-core/components/dialog-manager';
  import { Button } from '@openshock/svelte-core/components/ui/button';
  import { Input } from '@openshock/svelte-core/components/ui/input';
  import { Label } from '@openshock/svelte-core/components/ui/label';
  import CircleCheck from '@lucide/svelte/icons/circle-check';
  import Unlink from '@lucide/svelte/icons/unlink';
  import Wifi from '@lucide/svelte/icons/wifi';
  import WifiOff from '@lucide/svelte/icons/wifi-off';

  function isValidLinkCode(str: string) {
    if (typeof str != 'string') return false;
    for (let i = 0; i < str.length; i++) {
      if (str[i] < '0' || str[i] > '9') return false;
    }
    return true;
  }

  let linkCode: string = $state('');
  let linkCodeValid = $derived(isValidLinkCode(linkCode));
  let accountLinked = $derived(hubState.accountLinked);
  let wifiConnected = $derived(hubState.wifiConnectedBSSID !== null);
  let linking = $state(false);
  // Pair codes are exactly 6 digits; the hub rejects any other length
  let canLink = $derived(linkCodeValid && linkCode.length === 6 && !linking);

  async function handleLinkAccount(e: SubmitEvent) {
    e.preventDefault();
    if (!canLink) return;
    linking = true;
    await linkAccount(linkCode);
    linking = false;
  }

  async function handleUnlink() {
    const result = await dialog.confirm({
      title: 'Unlink account?',
      desc: 'The hub goes offline from OpenShock and cannot be controlled remotely until you link it again with a new pair code.',
      confirmButtonText: 'Unlink',
    });
    if (!result.confirmed) return;
    await unlinkAccount();
  }
</script>

<div class="flex flex-col gap-4">
  <SectionHeader
    title="Account Linking"
    description="Link this hub to your OpenShock account to control it remotely."
  />

  <!-- WiFi status -->
  {#if wifiConnected}
    <div class="border-success/30 bg-success/10 flex items-center gap-2 rounded-lg border p-3">
      <Wifi class="text-success h-4 w-4 shrink-0" />
      <p class="text-sm">WiFi connected</p>
    </div>
  {:else}
    <div class="border-warning/30 bg-warning/10 flex items-center gap-2 rounded-lg border p-3">
      <WifiOff class="text-warning h-4 w-4 shrink-0" />
      <p class="text-sm">WiFi not connected</p>
    </div>
  {/if}

  <!-- Account status -->
  {#if accountLinked}
    <div
      class="border-success/30 bg-success/10 flex items-center justify-between rounded-lg border p-4"
    >
      <div class="flex items-center gap-2">
        <CircleCheck class="text-success h-5 w-5" />
        <p class="text-sm font-medium">Account linked</p>
      </div>
      <Button variant="outline" size="sm" onclick={handleUnlink}>
        <Unlink class="mr-1.5 h-4 w-4" />
        Unlink
      </Button>
    </div>
  {:else}
    <div class="flex flex-col gap-2">
      <Label for="account-link-code">Pair Code</Label>
      <p class="text-muted-foreground text-xs">
        On the OpenShock website, open Hubs and choose Pair from this hub's menu.
      </p>
      <form class="flex gap-2" onsubmit={handleLinkAccount}>
        <Input
          aria-invalid={!linkCodeValid}
          type="text"
          id="account-link-code"
          inputmode="numeric"
          pattern="[0-9]*"
          maxlength={6}
          placeholder="Enter pair code"
          bind:value={linkCode}
        />
        <Button type="submit" disabled={!canLink}>Link</Button>
      </form>
    </div>
  {/if}
</div>
