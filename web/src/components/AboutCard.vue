<script setup lang="ts">
import { ref, watch } from "vue";
import { playAboutParticles } from "../about-particles";
import { call } from "../bridge";
import UiButton from "./UiButton.vue";
import UiIcon from "./UiIcon.vue";

const props = defineProps<{
  open: boolean;
  version: string;
  t: (key: string) => string;
}>();
defineEmits<{ close: [] }>();

const contributors = ["EthanZer0", "Link2323", "yuisatomi"];
const projectUrl = "https://github.com/EthanZer0/FaceLogin";
const projectError = ref(false);
let openingProject = false;

async function openProject(event: MouseEvent) {
  if (!window.chrome?.webview) return;
  event.preventDefault();
  if (openingProject) return;
  openingProject = true;
  projectError.value = false;
  try {
    await call("openProject");
  } catch {
    projectError.value = true;
  } finally {
    openingProject = false;
  }
}

const canvas = ref<HTMLCanvasElement>();
watch(
  [canvas, () => props.open],
  ([surface, open], _, onCleanup) => {
    if (!surface || !open) return;
    const stop = playAboutParticles(surface);
    if (stop) onCleanup(stop);
  },
  { flush: "post" },
);
</script>

<template>
  <div class="about-card">
    <header class="about-head">
      <svg class="about-mark" viewBox="0 0 32 32" aria-hidden="true">
        <rect
          x="1"
          y="1"
          width="30"
          height="30"
          rx="3"
          fill="none"
          stroke="#e2e5ea"
        />
        <path
          d="M9 1H1v8m22-8h8v8M1 23v8h8m14 0h8v-8"
          fill="none"
          stroke="currentColor"
          stroke-width="2"
          stroke-linejoin="round"
        />
      </svg>
      <div>
        <h2>FaceLogin <span>Console</span></h2>
        <p class="about-version">{{ t("about.version") }} {{ version }}</p>
      </div>
    </header>

    <section class="about-contributors">
      <h3>{{ t("about.contributors") }}</h3>
      <ul>
        <li v-for="name in contributors" :key="name">{{ name }}</li>
      </ul>
    </section>

    <a
      class="about-project"
      :href="projectUrl"
      target="_blank"
      rel="noopener noreferrer"
      draggable="false"
      @click="openProject"
    >
      <svg class="about-github" viewBox="0 0 16 16" aria-hidden="true">
        <path
          d="M8 0C3.58 0 0 3.58 0 8c0 3.54 2.29 6.53 5.47 7.59.4.07.55-.17.55-.38 0-.19-.01-.82-.01-1.49-2.01.37-2.53-.49-2.69-.94-.09-.23-.48-.94-.82-1.13-.28-.15-.68-.52-.01-.53.63-.01 1.08.58 1.23.82.72 1.21 1.87.87 2.33.66.07-.52.28-.87.51-1.07-1.78-.2-3.64-.89-3.64-3.95 0-.87.31-1.59.82-2.15-.08-.2-.36-1.02.08-2.12 0 0 .67-.21 2.2.82.64-.18 1.32-.27 2-.27.68 0 1.36.09 2 .27 1.53-1.04 2.2-.82 2.2-.82.44 1.1.16 1.92.08 2.12.51.56.82 1.27.82 2.15 0 3.07-1.87 3.75-3.65 3.95.29.25.54.73.54 1.48 0 1.07-.01 1.93-.01 2.2 0 .21.15.46.55.38A8.01 8.01 0 0 0 16 8c0-4.42-3.58-8-8-8z"
        />
      </svg>
      <span>GitHub</span>
      <span class="about-project-action">{{ t("about.viewProject") }}</span>
      <UiIcon name="external" :size="13" />
    </a>
    <p v-if="projectError" class="about-project-error" role="alert">
      {{ t("about.projectOpenFailed") }}
    </p>
    <p class="about-credit" lang="en">
      <span>Made with</span>
      <svg viewBox="0 0 16 16" aria-hidden="true">
        <path
          d="M8 14 1.9 8a3.8 3.8 0 0 1 5.4-5.4l.7.7.7-.7A3.8 3.8 0 1 1 14.1 8Z"
        />
      </svg>
      <span>by EthanZer0</span>
    </p>

    <UiButton
      class="about-close"
      variant="primary"
      autofocus
      @click="$emit('close')"
    >
      {{ t("ui.close") }}
    </UiButton>
    <canvas ref="canvas" class="about-particles" aria-hidden="true"></canvas>
  </div>
</template>
