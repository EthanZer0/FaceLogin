<script setup lang="ts">
import { computed, nextTick, ref } from "vue";
import type { Choice, ChoiceValue } from "../controls";
const props = withDefaults(
  defineProps<{
    modelValue: ChoiceValue;
    options: Choice[];
    label: string;
    disabled?: boolean;
  }>(),
  { disabled: false },
);
const emit = defineEmits<{ "update:modelValue": [value: ChoiceValue] }>();
const buttons = ref<HTMLButtonElement[]>([]);
const selected = computed(() =>
  props.options.findIndex((option) => option.value === props.modelValue),
);
function choose(index: number) {
  const option = props.options[index];
  if (!option || option.disabled || props.disabled) return;
  emit("update:modelValue", option.value);
}
function nextIndex(from: number, direction: number) {
  for (let step = 1; step <= props.options.length; step++) {
    const index =
      (((from + direction * step) % props.options.length) +
        props.options.length) %
      props.options.length;
    if (!props.options[index].disabled) return index;
  }
  return -1;
}
async function key(event: KeyboardEvent, index: number) {
  if (props.disabled) return;
  let target = -1;
  if (event.key === "ArrowRight" || event.key === "ArrowDown")
    target = nextIndex(index, 1);
  else if (event.key === "ArrowLeft" || event.key === "ArrowUp")
    target = nextIndex(index, -1);
  else if (event.key === "Home") target = nextIndex(-1, 1);
  else if (event.key === "End") target = nextIndex(0, -1);
  if (target < 0) return;
  event.preventDefault();
  choose(target);
  await nextTick();
  buttons.value[target]?.focus();
}
</script>
<template>
  <div class="ui-segmented" role="radiogroup" :aria-label="label">
    <button
      v-for="(option, index) in options"
      :key="option.value"
      ref="buttons"
      type="button"
      role="radio"
      :aria-checked="option.value === modelValue"
      :disabled="disabled || option.disabled"
      :class="{ selected: option.value === modelValue }"
      @click="choose(index)"
      @keydown="key($event, index)"
    >
      {{ option.label }}
    </button>
  </div>
</template>
