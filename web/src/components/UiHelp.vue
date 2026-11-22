<script setup lang="ts">
import { ref, onMounted, onBeforeUnmount, nextTick, useId } from "vue";
import UiIcon from "./UiIcon.vue";
import { placeHint } from "../controls";
import { useHoverHint } from "../hover-hint";
withDefaults(
  defineProps<{ text: string; label: string; variant?: "info" | "warning" }>(),
  { variant: "info" },
);
const id = "help-" + useId(),
  trigger = ref<HTMLButtonElement>(),
  bubble = ref<HTMLElement>();
const target = ref<HTMLElement | string>("body");
const position = ref<Record<string, string>>({});
const ready = ref(false);
const { open, enter, leave } = useHoverHint(() => {
  void show();
});
async function show() {
  ready.value = false;
  target.value = trigger.value?.closest("dialog") || "body";
  await nextTick();
  locate();
}
function locate() {
  if (!open.value || !trigger.value || !bubble.value) return;
  const rect = trigger.value.getBoundingClientRect();
  if (rect.bottom <= 0 || rect.top >= innerHeight) {
    leave();
    return;
  }
  // Let content determine the box size. Menus may scroll; explanatory hints do not.
  bubble.value.style.maxWidth =
    Math.max(0, Math.min(320, innerWidth - 24)) + "px";
  const natural = bubble.value.getBoundingClientRect();
  const point = placeHint(rect, natural, {
    width: innerWidth,
    height: innerHeight,
  });
  position.value = { left: point.left + "px", top: point.top + "px" };
  ready.value = true;
}
function escape(event: KeyboardEvent) {
  if (event.key === "Escape" && open.value) {
    event.preventDefault();
    event.stopPropagation();
    leave();
  }
}
onMounted(() => {
  document.addEventListener("keydown", escape);
  window.addEventListener("resize", locate);
  document.addEventListener("scroll", leave, true);
});
onBeforeUnmount(() => {
  leave();
  document.removeEventListener("keydown", escape);
  window.removeEventListener("resize", locate);
  document.removeEventListener("scroll", leave, true);
});
</script>
<template>
  <span class="help-anchor"
    ><button
      ref="trigger"
      type="button"
      class="help-trigger"
      :class="{ 'help-warning': variant === 'warning' }"
      :aria-label="label + ': ' + text"
      :aria-describedby="open ? id : undefined"
      @mouseenter="enter"
      @mouseleave="leave"
    >
      <UiIcon :name="variant" :size="16" /></button
  ></span>
  <Teleport :to="target"
    ><Transition name="hint"
      ><div
        v-if="open"
        :id="id"
        ref="bubble"
        class="help-popup"
        role="tooltip"
        :style="[position, { visibility: ready ? 'visible' : 'hidden' }]"
      >
        {{ text }}
      </div></Transition
    ></Teleport
  >
</template>
