<script setup lang="ts">
import {
  computed,
  ref,
  watch,
  nextTick,
  onMounted,
  onBeforeUnmount,
} from "vue";
import { sliderPercent, sliderValue } from "../controls";
const props = withDefaults(
  defineProps<{
    modelValue: number;
    min: number;
    max: number;
    step: number;
    id: string;
    disabled?: boolean;
    outsideRangeLabel: string;
  }>(),
  {
    disabled: false,
  },
);
const emit = defineEmits<{ "update:modelValue": [value: number] }>();
const value = computed(() =>
  sliderValue(props.modelValue, props.min, props.max, props.step),
);
const percent = computed(() =>
  sliderPercent(value.value, props.min, props.max),
);
const saved = computed(() => Number(props.modelValue.toFixed(2)));
const outsideRange = computed(
  () => saved.value < props.min || saved.value > props.max,
);
const formatted = computed(() =>
  (outsideRange.value ? saved.value : value.value).toFixed(2),
);
const input = ref<HTMLInputElement>();
const bubble = ref<HTMLElement>();
const hovered = ref(false),
  dragging = ref(false),
  keyboard = ref(false);
const visible = computed(
  () => !props.disabled && (hovered.value || dragging.value || keyboard.value),
);
const target = ref<HTMLElement | string>("body");
const position = ref<Record<string, string>>({ visibility: "hidden" });
function locate() {
  if (!visible.value || !input.value || !bubble.value) return;
  const rect = input.value.getBoundingClientRect();
  const center = rect.left + 8 + ((rect.width - 16) * percent.value) / 100;
  const size = bubble.value.getBoundingClientRect();
  position.value = {
    left:
      Math.max(
        8,
        Math.min(center - size.width / 2, innerWidth - size.width - 8),
      ) + "px",
    top: Math.max(8, rect.top + rect.height / 2 - 8 - 6 - size.height) + "px",
    visibility: "visible",
  };
}
function hover(event: PointerEvent) {
  if (!input.value) return;
  const rect = input.value.getBoundingClientRect();
  const center = rect.left + 8 + ((rect.width - 16) * percent.value) / 100;
  hovered.value =
    Math.abs(event.clientX - center) <= 12 &&
    Math.abs(event.clientY - (rect.top + rect.height / 2)) <= 14;
}
function release() {
  dragging.value = false;
}
function hide() {
  hovered.value = dragging.value = keyboard.value = false;
}
watch(
  () => props.disabled,
  (disabled) => {
    if (disabled) hide();
  },
);
watch([visible, percent, formatted], async () => {
  if (!visible.value) return;
  target.value = input.value?.closest("dialog") || "body";
  position.value = { visibility: "hidden" };
  await nextTick();
  locate();
});
onMounted(() => {
  window.addEventListener("pointerup", release);
  window.addEventListener("pointercancel", hide);
  window.addEventListener("blur", hide);
  window.addEventListener("resize", locate);
  document.addEventListener("scroll", hide, true);
});
onBeforeUnmount(() => {
  window.removeEventListener("pointerup", release);
  window.removeEventListener("pointercancel", hide);
  window.removeEventListener("blur", hide);
  window.removeEventListener("resize", locate);
  document.removeEventListener("scroll", hide, true);
});
function update(event: Event) {
  const input = event.target as HTMLInputElement;
  emit("update:modelValue", Number(input.value));
}
</script>
<template>
  <div class="ui-slider">
    <input
      ref="input"
      :id="id"
      type="range"
      :min="min"
      :max="max"
      :step="step"
      :value="value"
      :disabled="disabled"
      :aria-describedby="outsideRange ? id + '-range-note' : undefined"
      :aria-valuetext="formatted"
      :style="{ '--slider-percent': percent + '%' }"
      @input="update"
      @pointermove="hover"
      @pointerleave="hovered = false"
      @pointerdown="
        dragging = true;
        keyboard = false;
      "
      @focus="keyboard = !!input?.matches(':focus-visible')"
      @keydown="keyboard = true"
      @blur="hide"
    />
    <Teleport :to="target">
      <Transition name="hint">
        <output
          v-if="visible"
          :id="id + '-value'"
          ref="bubble"
          class="slider-value"
          :for="id"
          :style="position"
          aria-live="off"
          >{{ formatted }}</output
        >
      </Transition>
    </Teleport>
    <div class="slider-scale" aria-hidden="true">
      <span>{{ min.toFixed(2) }}</span>
      <span>{{ max.toFixed(2) }}</span>
    </div>
    <p v-if="outsideRange" :id="id + '-range-note'" class="slider-range-note">
      {{ outsideRangeLabel }}
    </p>
  </div>
</template>
