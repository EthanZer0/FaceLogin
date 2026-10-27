export const iconPaths = {
  power: "M12 3v9M7 5.8a8 8 0 1 0 10 0",
  close: "m6 6 12 12M18 6 6 18",
  chevron: "m7 10 5 5 5-5",
  check: "m5 12 4 4L19 6",
  refresh: "M20 11a8 8 0 1 0-2.3 6.7M20 4v7h-7",
  shield: "M12 3 3 7v5c0 5 9 9 9 9s9-4 9-9V7l-9-4ZM8 12l3 3 5-6",
  plus: "M12 5v14M5 12h14",
  edit: "m15 5 4 4M4 20l5-1L20 8a2.8 2.8 0 0 0-4-4L5 15l-1 5Z",
  trash: "M4 7h16M9 7V4h6v3M6 7l1 13h10l1-13M10 11v5M14 11v5",
  camera: "M4 7h4l2-3h4l2 3h4v13H4V7ZM16 13a4 4 0 1 1-8 0 4 4 0 0 1 8 0Z",
  stop: "M6 6h12v12H6Z",
  external: "M14 4h6v6M20 4l-9 9M10 4H4v16h16v-6",
  download: "M12 3v12m-5-5 5 5 5-5M4 16v5h16v-5",
  info: "M12 11v6M12 7v.01M22 12a10 10 0 1 1-20 0 10 10 0 0 1 20 0Z",
  warning: "m12 3 10 18H2L12 3ZM12 9v5M12 17v.01",
  spinner: "M21 12a9 9 0 1 1-9-9",
} as const;
export type IconName = keyof typeof iconPaths | "brand";
