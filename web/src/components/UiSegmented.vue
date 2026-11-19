<script setup lang="ts">
import { computed, nextTick, onMounted, onBeforeUnmount, ref, useId } from "vue";
import type { CSSProperties } from "vue";
import { placeHint } from "../controls";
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
const hint = ref<HTMLElement>();
const anchor = ref<number>();
const position = ref<CSSProperties>({ left: "0px", top: "0px", visibility: "hidden" });
const hintId = useId();
const hintText = computed(() => anchor.value === undefined ? "" : props.options[anchor.value]?.hint ?? "");
function hideHint() {
  anchor.value = undefined;
}
async function showHint(index: number) {
  hideHint();
  if (!props.options[index]?.hint) return;
  position.value = { left: "0px", top: "0px", visibility: "hidden" };
  anchor.value = index;
  await nextTick();
  if (anchor.value !== index || !hint.value) return;
  const rect = buttons.value[index]?.getBoundingClientRect();
  if (!rect) return;
  const point = placeHint(rect, hint.value.getBoundingClientRect(), {
    width: innerWidth, height: innerHeight,
  });
  position.value = { left: point.left + "px", top: point.top + "px", visibility: "visible" };
}
onMounted(() => {
  document.addEventListener("scroll", hideHint, true);
  window.addEventListener("resize", hideHint);
});
onBeforeUnmount(() => {
  document.removeEventListener("scroll", hideHint, true);
  window.removeEventListener("resize", hideHint);
});
const selected = computed(() =>
  props.options.findIndex((option) => option.value === props.modelValue),
);
function choose(index: number) {
  const option = props.options[index];
  if (!option || option.disabled || props.disabled) return;
  hideHint();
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
  if (!props.options[target].actionOnly) choose(target);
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
      :aria-describedby="anchor === index && hintText ? hintId : undefined"
      @mouseenter="showHint(index)"
      @mouseleave="hideHint"
      @focus="($event.target as HTMLElement).matches(':focus-visible') && showHint(index)"
      @blur="hideHint"
      @keydown.esc="hideHint"
      @click="choose(index)"
      @keydown="key($event, index)"
    >
      {{ option.label }}
    </button>
  </div>
  <Teleport to="body">
    <Transition name="hint">
      <div v-if="hintText" ref="hint" :id="hintId" role="tooltip" class="help-popup model-option-hint" :style="position">
        {{ hintText }}
      </div>
    </Transition>
  </Teleport>
</template>
