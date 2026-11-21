<script setup lang="ts">
import { computed } from "vue";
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
const percent = computed(() => sliderPercent(value.value, props.min, props.max));
const saved = computed(() => Number(props.modelValue.toFixed(2)));
const outsideRange = computed(
  () => saved.value < props.min || saved.value > props.max,
);
const formatted = computed(
  () => (outsideRange.value ? saved.value : value.value).toFixed(2),
);
function update(event: Event) {
  const input = event.target as HTMLInputElement;
  emit("update:modelValue", Number(input.value));
}
</script>
<template>
  <div class="ui-slider">
    <input
      :id="id"
      type="range"
      :min="min"
      :max="max"
      :step="step"
      :value="value"
      :disabled="disabled"
      :aria-describedby="outsideRange ? id + '-value ' + id + '-range-note' : undefined"
      :aria-valuetext="value.toFixed(2)"
      :style="{ '--slider-percent': percent + '%' }"
      @input="update"
    />
    <output :id="id + '-value'" class="slider-value" :for="id" aria-live="off">
      {{ formatted }}
    </output>
    <div class="slider-scale" aria-hidden="true">
      <span>{{ min.toFixed(2) }}</span>
      <span>{{ max.toFixed(2) }}</span>
    </div>
    <p v-if="outsideRange" :id="id + '-range-note'" class="slider-range-note">
      {{ outsideRangeLabel }}
    </p>
  </div>
</template>
