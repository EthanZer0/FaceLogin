<script setup lang="ts">
import { ref, onMounted, onBeforeUnmount, nextTick, useId } from "vue";
import UiIcon from "./UiIcon.vue";
import { placePopup } from "../controls";
const props = defineProps<{ text: string; label: string }>();
const id = "help-" + useId(),
  trigger = ref<HTMLButtonElement>(),
  bubble = ref<HTMLElement>(),
  open = ref(false),
  pinned = ref(false),
  target = ref<HTMLElement | string>("body");
const position = ref<Record<string, string>>({});
let timer: ReturnType<typeof setTimeout> | undefined;
async function show() {
  clearTimeout(timer);
  target.value = trigger.value?.closest("dialog") || "body";
  open.value = true;
  await nextTick();
  locate();
}
function locate() {
  if (!open.value || !trigger.value) return;
  const rect = trigger.value.getBoundingClientRect();
  if (rect.bottom <= 0 || rect.top >= innerHeight) {
    close();
    return;
  }
  // Measure wrapped text at its final width before choosing above/below placement.
  if (bubble.value)
    bubble.value.style.width = Math.min(300, innerWidth - 16) + "px";
  const box = placePopup(
    rect,
    Math.min(300, innerWidth - 16),
    bubble.value?.scrollHeight || 100,
    { width: innerWidth, height: innerHeight },
  );
  position.value = {
    left: box.left + "px",
    top: box.top + "px",
    width: box.width + "px",
    maxHeight: box.maxHeight + "px",
  };
}
function keepOpen() {
  clearTimeout(timer);
}
function close() {
  clearTimeout(timer);
  open.value = pinned.value = false;
}
function leave() {
  clearTimeout(timer);
  if (!pinned.value)
    timer = setTimeout(() => {
      if (document.activeElement !== trigger.value) open.value = false;
    }, 100);
}
function hover() {
  clearTimeout(timer);
  timer = setTimeout(show, 150);
}
function toggle() {
  if (pinned.value) close();
  else {
    pinned.value = true;
    void show();
  }
}
function outside(event: PointerEvent) {
  if (
    !trigger.value?.contains(event.target as Node) &&
    !bubble.value?.contains(event.target as Node)
  )
    close();
}
function escape(event: KeyboardEvent) {
  if (event.key === "Escape" && open.value) {
    event.preventDefault();
    event.stopPropagation();
    close();
  }
}
onMounted(() => {
  document.addEventListener("pointerdown", outside);
  document.addEventListener("keydown", escape);
  window.addEventListener("resize", locate);
  document.addEventListener("scroll", locate, true);
});
onBeforeUnmount(() => {
  close();
  document.removeEventListener("pointerdown", outside);
  document.removeEventListener("keydown", escape);
  window.removeEventListener("resize", locate);
  document.removeEventListener("scroll", locate, true);
});
</script>
<template>
  <span class="help-anchor"
    ><button
      ref="trigger"
      type="button"
      class="help-trigger"
      :aria-label="label"
      :aria-describedby="open ? id : undefined"
      @mouseenter="hover"
      @mouseleave="leave"
      @focus="show"
      @blur="leave"
      @click="toggle"
      @keydown.esc.stop.prevent="close"
    >
      <UiIcon name="info" :size="16" /></button
  ></span>
  <Teleport :to="target"
    ><Transition name="popover"
      ><div
        v-if="open"
        :id="id"
        ref="bubble"
        class="help-popup"
        role="tooltip"
        :style="position"
        @mouseenter="keepOpen"
        @mouseleave="leave"
      >
        {{ text }}
      </div></Transition
    ></Teleport
  >
</template>
