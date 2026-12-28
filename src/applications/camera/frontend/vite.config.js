import {defineConfig} from 'vite'
import {svelte} from '@sveltejs/vite-plugin-svelte'
import {viteSingleFile} from "vite-plugin-singlefile"

const response_settings = {
    mac: "02:00:00:00:00:01",
    name: "Beken-000001",
    ap_ssid: "camera",
    ap_channel: 6,
    ap_enabled: true,
    sta_ssid: "",
    sta_password: "",
    sta_enabled: false,
    led_enabled: true,
    telnet_enabled: true,
}

const response_system = {
    version: 'v0.0.0-mock',
    board: 'board-name',
    uptime_s: 0,
    free_heap: 65816,
    network: {
        ip: '127.0.0.1',
        mask: '255.255.255.0',
        gw: '127.0.0.1',
    },
    rssi: -48,
    sta_channel: 6,
    ap_channel: null,
}

const started = Date.now()

// An RTSP client comes and goes every 20 s; every other 20 s the stream fails, so the retry can be seen.
const phase = () => Math.floor((Date.now() - started) / 20000) % 4
const streamFails = () => phase() === 3

let ir = false

const response_stats = () => {
    const elapsed_ms = Date.now() - started
    const viewers = [{viewer: 'web', peer: '127.0.0.1', elapsed_ms, frames: Math.floor(elapsed_ms / 100)}]
    if (phase() === 1) {
        const rtsp_ms = elapsed_ms % 20000
        viewers.push({viewer: 'rtsp', peer: '192.168.1.20', elapsed_ms: rtsp_ms, frames: Math.floor(rtsp_ms / 100)})
    }
    return {
        sensor: 'hi704',
        running: true,
        ir,
        camera_frames: Math.floor(elapsed_ms / 100),
        camera_lost: 0,
        frame_bytes: 38000 + Math.floor(Math.random() * 6000),
        viewers,
    }
}

const response_scan = {
    status: 'ok',
    networks: [
        {ssid: 'HomeWiFi', rssi: -42, channel: 6, security: 'WPA2'},
        {ssid: 'Neighbour', rssi: -71, channel: 11, security: 'WPA2'},
        {ssid: 'Guest', rssi: -80, channel: 1, security: 'open'},
    ],
}

const frame =`<svg xmlns="http://www.w3.org/2000/svg" width="640" height="480" viewBox="0 0 640 480">
<rect width="640" height="480" fill="#2b3a4a"/>
<path d="M0 0L640 480M640 0L0 480" stroke="#4d6178" stroke-width="2"/>
<text x="320" y="250" fill="#fff" font-family="sans-serif" font-size="32" text-anchor="middle">mock stream</text>
</svg>`

// Stands in for the device on the dev server.
const mockDevice = () => ({
    name: "mock-device",
    configureServer(server) {
        server.middlewares.use("/stream", (req, res) => {
            if (streamFails()) {
                res.statusCode = 503
                res.end()
                return
            }
            res.setHeader("Content-Type", "image/svg+xml")
            res.end(frame)
        })

        server.middlewares.use("/snapshot.jpg", (req, res) => {
            res.setHeader("Content-Type", "image/svg+xml")
            res.end(frame)
        })

        server.middlewares.use("/stats.json", (req, res) => {
            res.setHeader("Content-Type", "application/json")
            res.end(JSON.stringify(response_stats()))
        })

        server.middlewares.use("/ir", (req, res, next) => {
            if (req.method !== "PUT") return next()

            ir = req.url.endsWith("on=1")
            res.setHeader("Content-Type", "application/json")
            res.end(JSON.stringify({ir}))
        })

        server.middlewares.use("/settings.json", (req, res) => {
            res.setHeader("Content-Type", "application/json")
            res.end(JSON.stringify(response_settings))
        })

        server.middlewares.use("/settings", (req, res, next) => {
            if (req.method !== "POST") return next()

            let body = ""
            req.on("data", (chunk) => body += chunk)
            req.on("end", () => {
                Object.assign(response_settings, JSON.parse(body))
                res.setHeader("Content-Type", "application/json")
                res.end(JSON.stringify(response_settings))
            })
        })

        server.middlewares.use("/system.json", (req, res) => {
            res.setHeader("Content-Type", "application/json")
            response_system.uptime_s = Math.floor((Date.now() - started) / 1000)
            res.end(JSON.stringify(response_system))
        })

        server.middlewares.use("/scan.json", (req, res) => {
            res.setHeader("Content-Type", "application/json")
            setTimeout(() => res.end(JSON.stringify(response_scan)), 1500)
        })

        server.middlewares.use("/setup", (req, res, next) => {
            if (req.method !== "POST") return next()

            res.setHeader("Content-Type", "application/json")
            setTimeout(() => res.end(JSON.stringify({success: true, network: response_system.network})), 1500)
        })

        server.middlewares.use("/reboot", (req, res) => {
            res.setHeader("Content-Type", "application/json")
            res.end(JSON.stringify({success: Math.random() > 0.5}))
        })

        server.middlewares.use("/reset", (req, res) => {
            res.setHeader("Content-Type", "application/json")
            res.end(JSON.stringify({success: Math.random() > 0.5}))
        })
    },
})

// https://vitejs.dev/config/
export default defineConfig({
    plugins: [svelte(), viteSingleFile(), mockDevice()],
})
