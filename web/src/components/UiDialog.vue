<script setup lang="ts">
import { ref, watch, nextTick, onBeforeUnmount } from "vue";
import UiButton from "./UiButton.vue";
const props = defineProps<{
  open: boolean;
  busy?: boolean;
  title: string;
  closeLabel: string;
}>();
const emit = defineEmits<{ requestClose: []; opened: []; closed: [] }>();
const element = ref<HTMLDialogElement>(),
  closing = ref(false);
let fallback: ReturnType<typeof setTimeout> | undefined;
function finish() {
  if (!closing.value) return;
  clearTimeout(fallback);
  closing.value = false;
  element.value?.close();
  emit("closed");
}
function finishAnimation(event: AnimationEvent) {
  if (event.animationName === "dialog-out" && !event.pseudoElement) finish();
}
watch(
  () => props.open,
  async (value) => {
    await nextTick();
    if (value) {
      clearTimeout(fallback);
      closing.value = false;
      if (!element.value?.open) element.value?.showModal();
      emit("opened");
    } else if (element.value?.open) {
      closing.value = true;
      if (matchMedia("(prefers-reduced-motion: reduce)").matches) finish();
      else fallback = setTimeout(finish, 220);
    }
  },
  { flush: "post" },
);
function backdrop(event: MouseEvent) {
  if (props.busy || event.target !== element.value) return;
  const r = element.value.getBoundingClientRect();
  if (
    event.clientX < r.left ||
    event.clientX > r.right ||
    event.clientY < r.top ||
    event.clientY > r.bottom
  )
    emit("requestClose");
}
onBeforeUnmount(() => {
  clearTimeout(fallback);
  element.value?.close();
});
</script>
<template>
  <dialog
    ref="element"
    class="ui-dialog"
    :class="{ closing }"
    :aria-label="$slots.card ? title : undefined"
    :aria-labelledby="$slots.card ? undefined : 'dialog-title'"
    :aria-busy="busy"
    :inert="closing"
    @cancel.prevent="!busy && emit('requestClose')"
    @click="backdrop"
    @animationend.self="finishAnimation"
  >
    <slot v-if="$slots.card" name="card" />
    <template v-else>
      <header class="dialog-heading">
        <h2 id="dialog-title">{{ title }}</h2>
        <UiButton
          class="dialog-close"
          variant="ghost"
          icon="close"
          :aria-label="closeLabel"
          :disabled="busy || closing"
          @click="emit('requestClose')"
        />
      </header>
      <div class="dialog-content"><slot /></div>
      <div class="dialog-actions"><slot name="actions" /></div>
    </template>
  </dialog>
</template>
