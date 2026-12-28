<script>
    import {onMount} from "svelte";

    const rtspUrl = `rtsp://${location.hostname}/`;

    // A stream that fails (the camera did not start, or every viewer slot is taken) is tried again until
    // it plays.
    let streamSrc = "/stream";
    let streamFailed = false;
    let retryTimer = null;

    let stats = null;
    let fps = null;
    let last = null; // the previous sample of the camera frames, for the rate

    let copyMessage = null;
    let irMessage = null;

    const onStreamError = () => {
        streamFailed = true;
        clearTimeout(retryTimer);
        // A browser need not fire load for a multipart stream, so the picture is shown again on every try
        // and hidden only by the next error.
        retryTimer = setTimeout(() => {
            streamFailed = false;
            streamSrc = `/stream?t=${Date.now()}`;
        }, 3000);
    };

    const loadStats = async () => {
        try {
            const response = await fetch("/stats.json");
            stats = await response.json();

            const now = performance.now();
            if (last && stats.running && stats.camera_frames >= last.frames) {
                fps = (stats.camera_frames - last.frames) * 1000 / (now - last.time);
            } else {
                fps = null;
            }
            last = stats.running ? {frames: stats.camera_frames, time: now} : null;
        } catch (err) {
            console.error(err.message);
        }
    };

    const toggleIr = async () => {
        irMessage = null;
        try {
            const response = await fetch(`/ir?on=${stats.ir ? 0 : 1}`, {method: "PUT"});
            if (!response.ok) throw new Error(await response.text());
            const {ir} = await response.json();
            stats = {...stats, ir};
        } catch (err) {
            console.error(err.message);
            irMessage = `Error: ${err.message}`;
        }
    };

    onMount(() => {
        loadStats();
        const timer = setInterval(loadStats, 2000);
        return () => {
            clearInterval(timer);
            clearTimeout(retryTimer);
        };
    });

    // The clipboard API exists only on HTTPS or localhost, and the camera serves plain HTTP.
    const copyUrl = async (event) => {
        const input = event.currentTarget.previousElementSibling;
        try {
            if (navigator.clipboard) {
                await navigator.clipboard.writeText(rtspUrl);
            } else {
                input.select();
                if (!document.execCommand("copy")) throw new Error("copy refused");
            }
            copyMessage = "Copied";
        } catch (err) {
            input.select();
            copyMessage = "Press Ctrl+C";
        }
        setTimeout(() => copyMessage = null, 3000);
    };

    const formatElapsed = (ms) => {
        const seconds = Math.floor(ms / 1000);
        const minutes = Math.floor(seconds / 60);
        return `${minutes}:${String(seconds % 60).padStart(2, "0")}`;
    };

    const viewerNames = {web: "web", rtsp: "RTSP", snapshot: "snapshot"};
</script>

<div class="camera">
    {#if streamFailed}
        <div class="busy">No video, trying again...</div>
    {/if}
    <img src={streamSrc} alt="Camera stream" width="640" height="480" class:hidden={streamFailed}
         onerror={onStreamError}>
</div>

<div class="group">
    <label>
        RTSP<br>
        <input class="mono" value={rtspUrl} readonly size="28">
        <button type="button" onclick={copyUrl}>Copy</button>
        {#if copyMessage}<span>{copyMessage}</span>{/if}
    </label>
</div>

{#if stats && stats.ir != null}
    <div class="group">
        <button type="button" onclick={toggleIr}>{stats.ir ? "Turn IR light off" : "Turn IR light on"}</button>
        {#if irMessage}<span>{irMessage}</span>{/if}
    </div>
{/if}

{#if stats}
    <div class="group mono">
        <div>Sensor: {stats.sensor ?? "not started yet"}</div>
        {#if stats.running}
            <div>Camera frames: {stats.camera_frames}, lost {stats.camera_lost}{fps != null ? `, ${fps.toFixed(1)} fps` : ""}</div>
            <div>Last frame: {(stats.frame_bytes / 1024).toFixed(1)} KiB</div>
        {:else}
            <div>Camera: off</div>
        {/if}
        <h4>Viewers</h4>
        {#each stats.viewers as v}
            <div>{viewerNames[v.viewer] ?? v.viewer}, {v.peer ?? "unknown address"}: {formatElapsed(v.elapsed_ms)}, {v.frames} frames</div>
        {:else}
            <div>none</div>
        {/each}
    </div>
{/if}

<style>
    .camera {
        display: flex;
        flex-direction: column;
        justify-content: center;
        align-items: center;
    }

    img {
        max-width: 100%;
        height: auto;
    }

    .hidden {
        display: none;
    }

    .busy {
        padding: 2em;
    }

    .group {
        padding: .5em;
        margin: 1em 0;
        background: #eee;
    }

    .mono {
        font-family: monospace;
    }

    h4 {
        margin: .5em 0 0 0;
        font-size: 1em;
        font-weight: normal;
    }
</style>
