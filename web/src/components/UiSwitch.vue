<script setup lang="ts">
withDefaults(
  defineProps<{ modelValue: boolean; disabled?: boolean; label: string }>(),
  { disabled: false },
);
const emit = defineEmits<{ "update:modelValue": [value: boolean] }>();
</script>
<template>
  <button
    type="button"
    class="ui-switch"
    role="switch"
    :aria-label="label"
    :aria-checked="modelValue"
    :disabled="disabled"
    @click="emit('update:modelValue', !modelValue)"
  >
    <span />
  </button>
</template>
