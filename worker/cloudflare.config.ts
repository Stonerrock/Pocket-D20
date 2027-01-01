import { bindings, defineConfig } from "cf/config";
import * as entrypoint from "./src/index.ts" with { type: "cf-worker" };

export default defineConfig({
  worker: {
    name: "pocket-d20-scores",
    entrypoint,
    compatibilityDate: "2027-01-01",
    observability: {
      enabled: true,
      headSamplingRate: 1,
      traces: {
        enabled: true,
      },
    },
    env: {
      DB: bindings.d1({
        id: "425a0a53-00e6-42bf-9dd7-28637d940184",
        name: "pocket-d20-scores",
      }),
    },
  },
});
