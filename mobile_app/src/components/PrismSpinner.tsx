import React from 'react';

interface Props {
  /** Pixel size of the square spinner. */
  size?: number;
  strokeWidth?: number;
  className?: string;
}

/** Variable-arc SVG spinner: the arc length breathes while the ring rotates. */
export const PrismSpinner: React.FC<Props> = ({
  size = 14,
  strokeWidth = 1.8,
  className = '',
}) => (
  <svg
    className={`arc-spinner ${className}`.trim()}
    width={size}
    height={size}
    viewBox="0 0 24 24"
    fill="none"
    aria-hidden="true"
  >
    <circle
      cx="12"
      cy="12"
      r="9"
      stroke="currentColor"
      strokeWidth={strokeWidth}
      opacity="0.16"
    />
    <circle
      className="arc-spinner-arc"
      cx="12"
      cy="12"
      r="9"
      stroke="currentColor"
      strokeWidth={strokeWidth}
      strokeLinecap="round"
    />
  </svg>
);
