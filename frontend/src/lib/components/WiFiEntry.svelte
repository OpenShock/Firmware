<script lang="ts">
  import { hubState } from '#lib/stores/index.js';
  import { WifiAuthMode } from '#lib/_fbs/open-shock/serialization/types/wifi-auth-mode.js';
  import {
    forgetWifiNetwork,
    saveWifiNetwork,
    connectWifiNetwork,
    disconnectWifiNetwork,
  } from '#lib/api.js';
  import WiFiDetailsDialog from '#lib/components/WiFiDetailsDialog.svelte';
  import type { WiFiNetworkGroup } from '#lib/types/index.js';
  import { isValidWifiPassword } from '#lib/utils/wifiValidation.js';
  import { Button, buttonVariants } from '@openshock/svelte-core/components/ui/button';
  import {
    Dialog,
    DialogContent,
    DialogDescription,
    DialogFooter,
    DialogHeader,
    DialogTitle,
    DialogTrigger,
  } from '@openshock/svelte-core/components/ui/dialog';
  import { dialog } from '@openshock/svelte-core/components/dialog-manager';
  import { Input } from '@openshock/svelte-core/components/ui/input';
  import { Label } from '@openshock/svelte-core/components/ui/label';
  import ArrowRight from '@lucide/svelte/icons/arrow-right';
  import KeyRound from '@lucide/svelte/icons/key-round';
  import Link from '@lucide/svelte/icons/link';
  import Signal from '@lucide/svelte/icons/signal';
  import SignalHigh from '@lucide/svelte/icons/signal-high';
  import SignalLow from '@lucide/svelte/icons/signal-low';
  import SignalMedium from '@lucide/svelte/icons/signal-medium';
  import Trash2 from '@lucide/svelte/icons/trash-2';
  import Wifi from '@lucide/svelte/icons/wifi';
  import WifiOff from '@lucide/svelte/icons/wifi-off';

  interface Props {
    ssid: string;
    netgroup?: WiFiNetworkGroup;
  }

  let { ssid, netgroup }: Props = $props();

  let isPresent = $derived(netgroup != null);
  let isSaved = $derived(netgroup?.saved ?? true);

  let connectedBSSID = $derived(hubState.wifiConnectedBSSID);
  let isConnected = $derived(
    netgroup != null && netgroup.networks.some((n) => n.bssid === connectedBSSID)
  );
  let bestRssi = $derived(netgroup?.networks[0]?.rssi ?? -100);

  let connectDialogOpen = $state(false);
  let editPasswordDialogOpen = $state(false);
  let pendingPassword = $state<string | null>(null);
  let editPassword = $state<string | null>(null);
  let saving = $state(false);

  function wifiConnectOpen() {
    saveWifiNetwork(ssid, null, true);
  }

  async function wifiAuthenticate(e: SubmitEvent) {
    e.preventDefault();
    if (!pendingPassword || !isValidWifiPassword(pendingPassword) || saving) return;
    saving = true;
    const saved = await saveWifiNetwork(ssid, pendingPassword, true);
    saving = false;
    if (saved) handleConnectDialogOpenChange(false);
  }

  function wifiConnect() {
    connectWifiNetwork(ssid);
  }

  function wifiDisconnect() {
    disconnectWifiNetwork();
  }

  async function wifiForget() {
    const result = await dialog.confirm({
      title: `Forget ${ssid || 'this network'}?`,
      desc: isConnected
        ? 'The hub disconnects and deletes the saved password. You will need to enter it again to reconnect.'
        : 'The hub deletes the saved password. You will need to enter it again to reconnect.',
      confirmButtonText: 'Forget',
    });
    if (!result.confirmed) return;
    await forgetWifiNetwork(ssid);
  }

  async function wifiEditPassword(e: SubmitEvent) {
    e.preventDefault();
    if (!editPassword || !isValidWifiPassword(editPassword) || saving) return;
    saving = true;
    const saved = await saveWifiNetwork(ssid, editPassword, false);
    saving = false;
    if (saved) handleEditPasswordDialogOpenChange(false);
  }

  function handleConnectDialogOpenChange(open: boolean) {
    connectDialogOpen = open;
    if (!open) {
      pendingPassword = null;
    }
  }

  function handleEditPasswordDialogOpenChange(open: boolean) {
    editPasswordDialogOpen = open;
    if (!open) {
      editPassword = null;
    }
  }
</script>

<div
  class="mb-1 flex items-center justify-between rounded-md p-2 transition-colors {isConnected
    ? 'border-success/30 bg-success/10 border'
    : 'hover:bg-muted/50'}"
>
  <div class="flex min-w-0 flex-1 items-center gap-2">
    {#if isConnected}
      <Wifi class="text-success h-4 w-4 shrink-0" />
    {:else if !isPresent}
      <WifiOff class="text-muted-foreground h-4 w-4 shrink-0" />
    {:else if bestRssi > -50}
      <SignalHigh class="text-muted-foreground h-4 w-4 shrink-0" />
    {:else if bestRssi > -70}
      <SignalMedium class="text-muted-foreground h-4 w-4 shrink-0" />
    {:else if bestRssi > -85}
      <SignalLow class="text-muted-foreground h-4 w-4 shrink-0" />
    {:else}
      <Signal class="text-muted-foreground h-4 w-4 shrink-0" />
    {/if}

    <div class="min-w-0 flex-1">
      <span class="block truncate text-sm font-medium">{ssid}</span>
      <div class="text-muted-foreground flex items-center gap-2 text-xs">
        {#if isConnected}
          <span class="text-foreground">Connected</span>
        {:else if !isPresent}
          <span>Not in range</span>
        {:else if isSaved}
          <span>Saved</span>
        {/if}
        {#if isPresent}
          <span>{bestRssi} dBm</span>
        {/if}
        {#if netgroup && netgroup.security !== WifiAuthMode.Open}
          <span class="flex items-center gap-0.5">
            <KeyRound class="h-3 w-3" />
          </span>
        {/if}
      </div>
    </div>
  </div>

  <div class="flex shrink-0 items-center gap-1">
    <!-- Primary action: Connect or Disconnect -->
    {#if isConnected}
      <Button variant="ghost" size="icon" onclick={wifiDisconnect} title="Disconnect">
        <WifiOff class="text-destructive h-4 w-4" />
      </Button>
    {:else if isSaved}
      <Button variant="ghost" size="icon" onclick={wifiConnect} title="Connect">
        <ArrowRight class="text-success h-4 w-4" />
      </Button>
    {:else if netgroup && netgroup.security === WifiAuthMode.Open}
      <Button variant="ghost" size="icon" onclick={wifiConnectOpen} title="Connect">
        <ArrowRight class="text-success h-4 w-4" />
      </Button>
    {:else if netgroup}
      <Dialog bind:open={() => connectDialogOpen, handleConnectDialogOpenChange}>
        <DialogTrigger class={buttonVariants({ variant: 'ghost', size: 'icon' })} title="Connect">
          <Link class="text-success h-4 w-4" />
        </DialogTrigger>
        <DialogContent class="sm:max-w-[425px]">
          <DialogHeader>
            <DialogTitle>Connect to {ssid || 'network'}</DialogTitle>
            <DialogDescription>Enter the WiFi password.</DialogDescription>
          </DialogHeader>
          <form class="contents" onsubmit={wifiAuthenticate}>
            <div class="flex flex-row items-center gap-4 py-4">
              <Label for="wifi-password" class="text-right">Password</Label>
              <Input
                id="wifi-password"
                type="password"
                class="flex-1"
                placeholder="Minimum 8 characters"
                bind:value={pendingPassword}
              />
            </div>
            <DialogFooter>
              <Button variant="outline" onclick={() => handleConnectDialogOpenChange(false)}
                >Cancel</Button
              >
              <Button
                type="submit"
                disabled={!hubState.isReady ||
                  !isValidWifiPassword(pendingPassword ?? '') ||
                  saving}
              >
                Connect
              </Button>
            </DialogFooter>
          </form>
        </DialogContent>
      </Dialog>
    {/if}

    <!-- Edit password (saved + present + secured networks only) -->
    {#if isSaved && netgroup && netgroup.security !== WifiAuthMode.Open}
      <Dialog bind:open={() => editPasswordDialogOpen, handleEditPasswordDialogOpenChange}>
        <DialogTrigger
          class={buttonVariants({ variant: 'ghost', size: 'icon' })}
          title="Edit password"
        >
          <KeyRound class="h-4 w-4" />
        </DialogTrigger>
        <DialogContent class="sm:max-w-[425px]">
          <DialogHeader>
            <DialogTitle>Edit password for {ssid}</DialogTitle>
            <DialogDescription>Enter the new WiFi password.</DialogDescription>
          </DialogHeader>
          <form class="contents" onsubmit={wifiEditPassword}>
            <div class="flex flex-row items-center gap-4 py-4">
              <Label for="edit-password" class="text-right">Password</Label>
              <Input
                id="edit-password"
                type="password"
                class="flex-1"
                placeholder="Minimum 8 characters"
                bind:value={editPassword}
              />
            </div>
            <DialogFooter>
              <Button variant="outline" onclick={() => handleEditPasswordDialogOpenChange(false)}
                >Cancel</Button
              >
              <Button
                type="submit"
                disabled={!hubState.isReady || !isValidWifiPassword(editPassword ?? '') || saving}
              >
                Save
              </Button>
            </DialogFooter>
          </form>
        </DialogContent>
      </Dialog>
    {/if}

    <!-- Forget (saved networks only) -->
    {#if isSaved}
      <Button variant="ghost" size="icon" onclick={wifiForget} title="Forget network">
        <Trash2 class="text-destructive h-4 w-4" />
      </Button>
    {/if}

    <!-- Details (present networks only) -->
    {#if netgroup}
      <WiFiDetailsDialog group={netgroup} />
    {/if}
  </div>
</div>
