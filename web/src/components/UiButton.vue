<script setup lang="ts">
import UiIcon from "./UiIcon.vue";
import type { IconName } from "../icons";
withDefaults(
  defineProps<{
    variant?: "primary" | "secondary" | "ghost" | "danger";
    icon?: IconName;
    loading?: boolean;
    disabled?: boolean;
    type?: "button" | "submit" | "reset";
  }>(),
  { variant: "secondary", type: "button" },
);
</script>
<template>
  <button
    :type="type"
    class="ui-button"
    :class="['button-' + variant, { 'icon-only': !$slots.default }]"
    :disabled="disabled || loading"
    :aria-busy="loading || undefined"
  >
    <UiIcon
      v-if="loading || icon"
      :name="loading ? 'spinner' : icon!"
    /><slot />
  </button>
</template>
