<script>
    import {onMount} from "svelte";

    const rtspUrl = `rtsp://${location.hostname}/`;

    // The camera has one viewer at a time: while an RTSP client holds it the stream fails, and it is
    // tried again until it plays.
    let streamSrc = "/stream";
    let streamFailed = false;
    let retryTimer = null;

    let stats = null;
    let fps = null;
    let last = null; // the previous sample, for the rate

    let copyMessage = null;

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
            if (last && stats.viewer && stats.viewer === last.viewer && stats.frames >= last.frames) {
                fps = (stats.frames - last.frames) * 1000 / (now - last.time);
            } else {
                fps = null;
            }
            last = {viewer: stats.viewer, frames: stats.frames, time: now};
        } catch (err) {
            console.error(err.message);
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
</script>

<div class="camera">
    {#if streamFailed}
        <div class="busy">
            {#if stats && stats.viewer === "rtsp"}
                The camera is in use: RTSP, {stats.peer ?? "unknown address"}
            {:else if stats && stats.viewer === "web"}
                The camera is in use: web, {stats.peer ?? "unknown address"}
            {:else}
                No video, trying again...
            {/if}
        </div>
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

{#if stats}
    <div class="group mono">
        <div>Sensor: {stats.sensor ?? "not started yet"}</div>
        {#if stats.viewer}
            <div>Viewer: {stats.viewer === "rtsp" ? "RTSP" : "web"}, {stats.peer ?? "unknown address"}</div>
            <div>Session: {formatElapsed(stats.elapsed_ms)}</div>
            <div>Frames sent: {stats.frames}{fps != null ? `, ${fps.toFixed(1)} fps` : ""}</div>
            <div>Camera frames: {stats.camera_frames}, lost {stats.camera_lost}</div>
            <div>Last frame: {(stats.frame_bytes / 1024).toFixed(1)} KiB</div>
        {:else}
            <div>Viewer: none</div>
        {/if}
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
</style>
