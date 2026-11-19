<script setup lang="ts">
import { computed, useId } from "vue";
import { sliderPercent, sliderValue } from "../controls";
const props = withDefaults(
  defineProps<{
    modelValue: number;
    min: number;
    max: number;
    step: number;
    default: number;
    label: string;
    id?: string;
    disabled?: boolean;
    defaultLabel?: string;
    lowLabel?: string;
    resetLabel?: string;
  }>(),
  {
    id: undefined,
    disabled: false,
    defaultLabel: "默认",
    lowLabel: "低于默认值",
    resetLabel: "恢复默认",
  },
);
const emit = defineEmits<{ "update:modelValue": [value: number] }>();
const uid = useId();
const inputId = computed(() => props.id || "slider-" + uid);
const value = computed(() =>
  sliderValue(props.modelValue, props.min, props.max, props.step),
);
const percent = computed(() => sliderPercent(value.value, props.min, props.max));
const defaultPercent = computed(() =>
  sliderPercent(props.default, props.min, props.max),
);
const formatted = computed(() => value.value.toFixed(2));
const formattedDefault = computed(() => props.default.toFixed(2));
const isDefault = computed(
  () => Math.abs(value.value - props.default) < props.step / 2,
);
const isLow = computed(() => !isDefault.value && value.value < props.default);
const valueText = computed(
  () => `${formatted.value}${isDefault.value ? "，" + props.defaultLabel : isLow.value ? "，" + props.lowLabel : ""}`,
);
function update(event: Event) {
  const input = event.target as HTMLInputElement;
  emit("update:modelValue", Number(input.value));
}
function reset() {
  emit("update:modelValue", props.default);
}
</script>
<template>
  <div class="ui-slider" :class="{ disabled }">
    <div class="slider-head">
      <label :for="inputId">{{ label }}</label>
      <slot name="help" />
      <span class="slider-value">{{ formatted }}</span>
      <span v-if="isDefault" class="slider-tag">{{ defaultLabel }}</span>
      <span v-else-if="isLow" class="slider-tag warning">{{ lowLabel }}</span>
      <button
        v-if="!isDefault"
        type="button"
        class="slider-reset"
        :disabled="disabled"
        @click="reset"
      >
        {{ resetLabel }}
      </button>
    </div>
    <div class="slider-track">
      <input
        :id="inputId"
        type="range"
        :min="min"
        :max="max"
        :step="step"
        :value="value"
        :disabled="disabled"
        :aria-label="label"
        :aria-valuetext="valueText"
        :style="{ '--slider-percent': percent + '%' }"
        @input="update"
      />
      <span
        class="slider-default-mark"
        :style="{ left: defaultPercent + '%' }"
        aria-hidden="true"
      />
    </div>
    <div class="slider-scale" aria-hidden="true">
      <span>{{ min.toFixed(2) }}</span>
      <span>{{ formattedDefault }}</span>
      <span>{{ max.toFixed(2) }}</span>
    </div>
  </div>
</template>
