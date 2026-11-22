<script setup lang="ts">
import { iconPaths as paths, type IconName } from "../icons";
withDefaults(defineProps<{ name: IconName; size?: number }>(), { size: 18 });
</script>
<template>
  <svg
    :width="size"
    :height="size"
    viewBox="0 0 24 24"
    fill="none"
    stroke="currentColor"
    stroke-width="1.7"
    stroke-linecap="round"
    stroke-linejoin="round"
    aria-hidden="true"
    focusable="false"
    class="ui-icon"
    :class="{ spinning: name === 'spinner' }"
  >
    <template v-if="name === 'brand'">
      <path
        d="M3 8V5a2 2 0 0 1 2-2h3m8 0h3a2 2 0 0 1 2 2v3M3 16v3a2 2 0 0 0 2 2h2m10 0h2a2 2 0 0 0 2-2v-3"
      />
      <path
        d="M12 5c-3 0-4.6 2.3-4.6 5.4 0 2.4 1 4.4 2.6 5.2v1.1c-3 .7-5 2.3-5 5.3h14c0-3-2-4.6-5-5.3v-1.1c1.6-.8 2.6-2.8 2.6-5.2C16.6 7.3 15 5 12 5Z"
        fill="currentColor"
        stroke="none"
      />
    </template>
    <path
      v-else
      :d="paths[name] || paths.info"
      :fill="name === 'person' ? 'currentColor' : 'none'"
      :stroke="name === 'person' ? 'none' : 'currentColor'"
    />
  </svg>
</template>
