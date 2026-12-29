import { mutationFetch } from './mutationRequest'

export function savePayloadAppearance(slot, { name, category, icon }) {
  const keepIcon = icon === undefined ? '&keep_icon=1' : ''
  const url = `/manage:appearance?slot=${encodeURIComponent(slot)}&name=${encodeURIComponent(name)}&category=${encodeURIComponent(category)}${keepIcon}`
  const body = icon ? Uint8Array.from(atob(icon.split(',')[1]), byte => byte.charCodeAt(0)) : undefined
  return mutationFetch(url, body ? { body, headers: { 'Content-Type': 'image/png' } } : {})
}

export async function makePayloadIcon(file) {
  if (!['image/png', 'image/jpeg'].includes(file.type) || file.size > 5 * 1024 * 1024) {
    throw new Error('Choose a PNG or JPEG up to 5 MB')
  }

  const url = URL.createObjectURL(file)
  try {
    const image = new Image()
    await new Promise((resolve, reject) => {
      image.onload = resolve
      image.onerror = reject
      image.src = url
    })
    const scale = Math.min(1, 96 / Math.max(image.naturalWidth, image.naturalHeight))
    const canvas = document.createElement('canvas')
    canvas.width = Math.max(1, Math.round(image.naturalWidth * scale))
    canvas.height = Math.max(1, Math.round(image.naturalHeight * scale))
    canvas.getContext('2d').drawImage(image, 0, 0, canvas.width, canvas.height)
    return canvas.toDataURL('image/png')
  } finally {
    URL.revokeObjectURL(url)
  }
}
