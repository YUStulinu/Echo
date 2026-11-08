import { defineConfig } from "vite";

// In development the page talks to the Go server on 8730.
export default defineConfig({
  server: { port: 5181, proxy: { "/api": "http://127.0.0.1:8730" } },
});
