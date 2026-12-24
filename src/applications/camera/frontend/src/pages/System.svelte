<script>
    import {onMount} from "svelte";

    let version = null;
    let board = null;
    let network = null;
    let info = null;
    let rebootMessage = null;
    let resetMessage = null;
    let powerOffMessage = null;
    let updateFile = null;
    let updateMessage = null;
    let updating = false;

    const load = async () => {
        try {
            const response = await fetch("/system.json");
            info = await response.json();
            ({version, board, network} = info);
        } catch (err) {
            console.error(err.message);
        }
    };

    onMount(() => {
        load();
        const timer = setInterval(load, 5000);
        return () => clearInterval(timer);
    });

    const formatUptime = (seconds) => {
        const days = Math.floor(seconds / 86400);
        const hours = Math.floor(seconds / 3600) % 24;
        const minutes = Math.floor(seconds / 60) % 60;
        const time = `${String(hours).padStart(2, "0")}:${String(minutes).padStart(2, "0")}:${String(seconds % 60).padStart(2, "0")}`;
        return days > 0 ? `${days}d ${time}` : time;
    };

    const handleReboot = async () => {
        if (!confirm("Reboot?")) return;

        rebootMessage = null;
        try {
            const response = await fetch("/reboot", {
                method: "POST",
                headers: {"Content-Type": "application/json"},
                body: JSON.stringify({}),
            });
            const {success} = await response.json();
            if (success) {
                rebootMessage = "Rebooting...";
            } else {
                rebootMessage = "Something went wrong...";
            }
        } catch (err) {
            console.error(err.message);
            rebootMessage = `Error: ${err.message}`;
        }
    };
    const handlePowerOff = async () => {
        if (!confirm("Power off? Only the power key on the camera turns it on again.")) return;

        powerOffMessage = null;
        try {
            const response = await fetch("/poweroff", {method: "PUT"});
            if (!response.ok) throw new Error(await response.text());
            powerOffMessage = "Powering off...";
        } catch (err) {
            console.error(err.message);
            powerOffMessage = `Error: ${err.message}`;
        }
    };
    const handleReset = async () => {
        if (!confirm("Reset?")) return;

        resetMessage = null;
        try {
            const response = await fetch("/reset", {
                method: "POST",
                headers: {"Content-Type": "application/json"},
                body: JSON.stringify({}),
            });
            const {success} = await response.json();
            if (success) {
                resetMessage = "Done";
                setTimeout(() => resetMessage = null, 5000)
            } else {
                resetMessage = "Something went wrong...";
            }
        } catch (err) {
            console.error(err.message);
            resetMessage = `Error: ${err.message}`;
        }
    };
    const handleUpdate = async () => {
        if (!confirm("Update the firmware? Keep the camera powered.")) return;

        updating = true;
        updateMessage = "Uploading...";
        try {
            const response = await fetch("/ota", {method: "PUT", body: updateFile[0]});
            updateMessage = await response.text();
        } catch (err) {
            console.error(err.message);
            updateMessage = `Error: ${err.message}`;
        }
        updating = false;
    };
</script>

{#if version}
    <div class="group">
        <div>Version: {version}</div>
        <div>Board: {board}</div>
        <div>Uptime: {formatUptime(info.uptime_s)}</div>
        <div>Free memory: {(info.free_heap / 1024).toFixed(1)} KiB</div>
        {#if info.battery_mv != null}
            <div>Battery: {(info.battery_mv / 1000).toFixed(2)} V</div>
        {/if}
    </div>
{/if}

<div class="group">
    <h4>Network</h4>
    <div class="mono">IP: {(network && network.ip) ?? "not connected"}</div>
    {#if network}
        <div class="mono">Mask: {network.mask ?? "undefined"}</div>
        <div class="mono">Gateway: {network.gw ?? "undefined"}</div>
    {/if}
    {#if info && info.rssi != null}
        <div class="mono">Signal: {info.rssi} dBm, channel {info.sta_channel}</div>
    {/if}
    {#if info && info.ap_channel != null}
        <div class="mono">Access point: channel {info.ap_channel}</div>
    {/if}
</div>

<div class="group">
    <button on:click={handleReboot}>Reboot</button>
    {#if rebootMessage}
        <span>{rebootMessage}</span>
    {/if}
</div>

<div class="group">
    <button on:click={handlePowerOff}>Power off</button>
    {#if powerOffMessage}
        <span>{powerOffMessage}</span>
    {/if}
</div>

<div class="group">
    <button on:click={handleReset}>Reset</button>
    {#if resetMessage}
        <span>{resetMessage}</span>
    {/if}
</div>

<div class="group">
    <h4>Firmware update (.rbl)</h4>
    <input type="file" accept=".rbl" bind:files={updateFile}>
    <button on:click={handleUpdate} disabled={updating || !updateFile || !updateFile.length}>Update</button>
    {#if updateMessage}
        <span>{updateMessage}</span>
    {/if}
</div>

<style>
    h4 {
        margin: 0 0 .5em 0;
        font-size: 1em;
        font-weight: normal;
    }
    .group {
        padding: .5em;
        margin: 1em 0;
        background: #eee;
    }
    .mono {
        font-family: monospace;
    }
</style>
